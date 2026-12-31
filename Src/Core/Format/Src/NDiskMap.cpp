#include "NDiskMap.h"

#include <QtEndian>

#include "NDiskVolumes.h"

namespace NoAdZip
{

namespace
{

constexpr size_t MAX_RUNS = 2 * 1024 * 1024;
constexpr quint64 MAX_DISK_SIZE = 2ULL << 40;

}

NDiskMap::NDiskMap(NFileReaderPtr file, quint64 size)
    : file(std::move(file))
    , size(size)
    , left(size)
{
    if(size > MAX_DISK_SIZE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
}

void NDiskMap::AddData(quint64 offset, quint64 count)
{
    if(!count || count > this->left || offset > this->file->GetSize() || count > this->file->GetSize() - offset)
    {
        ThrowDamaged();
    }
    const quint64 start = this->size - this->left;
    this->left -= count;
    if(!this->runs.empty() && !this->runs.back().pattern && this->runs.back().offset + this->runs.back().size == offset)
    {
        this->runs.back().size += count;
        return;
    }
    if(this->runs.size() >= MAX_RUNS)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    this->runs.push_back({ start, offset, count, std::nullopt });
}

void NDiskMap::AddFill(quint64 count, quint32 pattern)
{
    if(!count || count > this->left || (pattern && count % 4))
    {
        ThrowDamaged();
    }
    const quint64 start = this->size - this->left;
    this->left -= count;
    if(!this->runs.empty() && this->runs.back().pattern == pattern)
    {
        this->runs.back().size += count;
        return;
    }
    if(this->runs.size() >= MAX_RUNS)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    this->runs.push_back({ start, 0, count, pattern });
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

NArchiveReaderPtr NDiskMap::Finish()
{
    if(this->left)
    {
        ThrowDamaged();
    }
    const auto map = std::make_shared<const NDiskMap>(std::move(*this));
    const auto disk = std::make_shared<NFileReader>(map->file, map->size, [map](quint64 offset, quint8* out, size_t size)
                                                    {
                                                        const size_t count = map->ReadAt(offset, out, size);
                                                        return count;
                                                    });
    NArchiveReaderPtr reader = NDiskVolumes::OpenDisk(disk, map->crc);
    return reader;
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
        if(!current.pattern)
        {
            if(this->file->ReadAt(current.offset + pos, target, count) != count)
            {
                ThrowDamaged();
            }
        }
        else if(*current.pattern == 0)
        {
            std::memset(target, 0, count);
        }
        else
        {
            std::array<quint8, sizeof(quint32)> bytes;
            qToLittleEndian(*current.pattern, bytes.data());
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
