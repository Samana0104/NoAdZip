#include "NDiskMap.h"

#include <QtEndian>

#include "NDiskVolumes.h"

namespace NoAdZip
{

namespace
{

constexpr size_t MAX_RUNS = 4 * 1024 * 1024;
constexpr quint64 MAX_DISK_SIZE = 64ULL << 40;

}

NDiskMap::NDiskMap(NFileReaderPtr file, quint64 size)
    : files{ std::move(file) }
    , cache(std::make_unique<NCache>())
    , size(size)
    , left(size)
{
    if(size > MAX_DISK_SIZE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
}

void NDiskMap::Add(NRun run)
{
    if(run.size == 0 || run.size > this->left)
    {
        ThrowDamaged();
    }
    run.start = this->size - this->left;
    this->left -= run.size;
    if(!this->runs.empty())
    {
        NRun& last = this->runs.back();
        const bool isSameFill = run.kind == NKind::FILL && last.kind == NKind::FILL && last.pattern == run.pattern;
        const bool isSameData = run.kind == NKind::DATA && last.kind == NKind::DATA && last.source == run.source && last.offset + last.size == run.offset;
        if(isSameFill || isSameData)
        {
            last.size += run.size;
            return;
        }
    }
    if(this->runs.size() >= MAX_RUNS)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    this->runs.push_back(run);
}

void NDiskMap::AddData(quint64 offset, quint64 count)
{
    const quint64 fileSize = this->files.front()->GetSize();
    if(offset > fileSize || count > fileSize - offset)
    {
        ThrowDamaged();
    }
    Add({ .offset = offset, .size = count, .kind = NKind::DATA });
}

void NDiskMap::AddFill(quint64 count, quint32 pattern)
{
    if(pattern != 0 && count % sizeof(quint32) != 0)
    {
        ThrowDamaged();
    }
    Add({ .size = count, .pattern = pattern, .kind = NKind::FILL });
}

void NDiskMap::AddOther(const NFileReaderPtr& other, quint64 offset, quint64 count)
{
    if(offset > other->GetSize() || count > other->GetSize() - offset)
    {
        ThrowDamaged();
    }
    const auto known = std::ranges::find(this->files, other);
    const quint32 number = static_cast<quint32>(known - this->files.begin());
    if(known == this->files.end())
    {
        this->files.push_back(other);
    }
    Add({ .offset = offset, .size = count, .source = number, .kind = NKind::DATA });
}

void NDiskMap::AddBase(quint64 count)
{
    const quint64 start = this->size - this->left;
    const quint64 baseSize = this->base ? this->base->GetSize() : 0;
    const quint64 available = std::min(count, baseSize - std::min(start, baseSize));
    if(available > 0)
    {
        Add({ .offset = start, .size = available, .source = this->baseNumber, .kind = NKind::DATA });
    }
    if(count > available || count == 0)
    {
        AddFill(count - available);
    }
}

void NDiskMap::AddPacked(const NExtent& packed, quint64 blockSize, quint64 count)
{
    constexpr quint64 MAX_BLOCK_SIZE = 64ULL * 1024 * 1024;
    const quint64 fileSize = this->files.front()->GetSize();
    if(packed.offset > fileSize || packed.size > fileSize - packed.offset || packed.size > MAX_BLOCK_SIZE || blockSize > MAX_BLOCK_SIZE || count > blockSize)
    {
        ThrowDamaged();
    }
    Add({ .offset = packed.offset, .size = count, .source = static_cast<quint32>(packed.size), .blockSize = static_cast<quint32>(blockSize), .kind = NKind::PACKED });
}

void NDiskMap::SetBase(NFileReaderPtr disk)
{
    this->base = disk;
    this->baseNumber = static_cast<quint32>(this->files.size());
    this->files.push_back(std::move(disk));
}

void NDiskMap::SetUnpack(NUnpack newUnpack)
{
    this->unpack = std::move(newUnpack);
}

void NDiskMap::SetChecksum(quint32 checksum)
{
    if(this->crc && *this->crc != checksum)
    {
        ThrowDamaged();
    }
    this->crc = checksum;
}

quint64 NDiskMap::Remaining() const
{
    return this->left;
}

NFileReaderPtr NDiskMap::MakeDisk()
{
    if(this->left > 0)
    {
        ThrowDamaged();
    }
    const auto map = std::make_shared<const NDiskMap>(std::move(*this));
    NFileReaderPtr disk = std::make_shared<NFileReader>(map->files.front(), map->size, [map](quint64 offset, quint8* out, size_t size)
                                                        {
                                                            const size_t count = map->ReadAt(offset, out, size);
                                                            return count;
                                                        });
    return disk;
}

NArchiveReaderPtr NDiskMap::Finish()
{
    const std::optional<quint32> checksum = this->crc;
    NArchiveReaderPtr reader = NDiskVolumes::OpenDisk(MakeDisk(), checksum);
    return reader;
}

std::shared_ptr<const std::vector<quint8>> NDiskMap::GetBlock(const NRun& run) const
{
    constexpr size_t MAX_BLOCKS = 64;
    {
        const std::scoped_lock lock(this->cache->mutex);
        const auto known = std::ranges::find(this->cache->blocks, run.start, [](const auto& block)
                                             {
                                                 return block.first;
                                             });
        if(known != this->cache->blocks.end())
        {
            this->cache->blocks.splice(this->cache->blocks.begin(), this->cache->blocks, known);
            return known->second;
        }
    }
    const QByteArray packed = this->files.front()->ReadBlock(run.offset, run.source);
    auto block = std::make_shared<const std::vector<quint8>>(this->unpack(packed, run.blockSize));
    if(block->size() < run.size)
    {
        ThrowDamaged();
    }
    const std::scoped_lock lock(this->cache->mutex);
    this->cache->blocks.emplace_front(run.start, block);
    if(this->cache->blocks.size() > MAX_BLOCKS)
    {
        this->cache->blocks.pop_back();
    }
    return block;
}

size_t NDiskMap::ReadAt(quint64 offset, quint8* out, size_t wanted) const
{
    const size_t total = static_cast<size_t>(std::min<quint64>(wanted, this->size - std::min(offset, this->size)));
    auto run = std::ranges::upper_bound(this->runs, offset, {}, &NRun::start);
    size_t done = 0;
    while(done < total)
    {
        const NRun& current = *std::prev(run);
        const quint64 pos = offset + done - current.start;
        const size_t count = static_cast<size_t>(std::min<quint64>(total - done, current.size - pos));
        quint8* const target = out + done;
        if(current.kind == NKind::DATA)
        {
            if(this->files[current.source]->ReadAt(current.offset + pos, target, count) != count)
            {
                ThrowDamaged();
            }
        }
        else if(current.kind == NKind::PACKED)
        {
            const std::shared_ptr<const std::vector<quint8>> block = GetBlock(current);
            std::memcpy(target, block->data() + pos, count);
        }
        else if(current.pattern == 0)
        {
            std::memset(target, 0, count);
        }
        else
        {
            std::array<quint8, sizeof(quint32)> bytes;
            qToLittleEndian(current.pattern, bytes.data());
            for(size_t index = 0; index < count; index++)
            {
                target[index] = bytes[(pos + index) % bytes.size()];
            }
        }
        done += count;
        ++run;
    }
    return total;
}

}
