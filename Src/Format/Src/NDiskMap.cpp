#include "NDiskMap.h"

#include <QFileInfo>
#include <QtEndian>

#include "NPackedReader.h"

namespace NoAdZip
{

namespace
{

constexpr size_t MAX_RUNS = 2 * 1024 * 1024;
constexpr quint64 MAX_DISK_SIZE = 2ULL << 40;

}

class NDiskMap::NSource final : public NByteSource
{
public:
    explicit NSource(std::shared_ptr<const NDiskMap> map)
        : map(std::move(map))
    {
    }

    size_t Read(quint8* out, size_t size) override
    {
        if(this->index == this->map->runs.size())
        {
            return 0;
        }
        const NRun& run = this->map->runs[this->index];
        const size_t count = static_cast<size_t>(std::min<quint64>(size, run.size - this->pos));
        if(!run.pattern)
        {
            if(this->map->file->ReadAt(run.offset + this->pos, out, count) != count)
            {
                ThrowDamaged();
            }
        }
        else if(*run.pattern == 0)
        {
            std::memset(out, 0, count);
        }
        else
        {
            std::array<quint8, 4> bytes;
            qToLittleEndian(*run.pattern, bytes.data());
            for(size_t i = 0; i < count; ++i)
            {
                out[i] = bytes[(this->pos + i) % bytes.size()];
            }
        }
        this->pos += count;
        if(this->pos == run.size)
        {
            ++this->index;
            this->pos = 0;
        }
        return count;
    }

private:
    std::shared_ptr<const NDiskMap> map;
    size_t index = 0;
    quint64 pos = 0;
};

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
    this->runs.push_back({ offset, count, std::nullopt });
}

void NDiskMap::AddFill(quint64 count, quint32 pattern)
{
    if(!count || count > this->left || (pattern && count % 4))
    {
        ThrowDamaged();
    }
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
    this->runs.push_back({ 0, count, pattern });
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
    auto reader = std::make_unique<NPackedReader>();
    NArchiveEntry entry;
    entry.path = QFileInfo(this->file->GetPath()).completeBaseName() + QStringLiteral(".raw");
    entry.size = static_cast<qint64>(this->size);
    const auto map = std::make_shared<const NDiskMap>(std::move(*this));
    reader->AddFile(std::move(entry), map->size, map->crc, [map]
                    {
                        auto source = std::make_unique<NSource>(map);
                        return source;
                    });
    return reader;
}

}
