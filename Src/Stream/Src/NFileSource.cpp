#include "NFileSource.h"

#include "NArchiveError.h"

namespace NoAdZip
{

NFileSource::NFileSource(NFileReaderPtr file, quint64 offset, quint64 size)
    : file(std::move(file))
{
    this->extents.push_back({ offset, size });
}

NFileSource::NFileSource(NFileReaderPtr file, std::vector<NExtent> extents)
    : file(std::move(file))
    , extents(std::move(extents))
{
}

size_t NFileSource::Read(quint8* out, size_t size)
{
    size_t count = 0;
    while(count == 0 && this->index < this->extents.size())
    {
        NExtent& extent = this->extents[this->index];
        if(extent.size == 0)
        {
            this->index++;
            continue;
        }
        count = this->file->ReadAt(extent.offset, out, static_cast<size_t>(std::min<quint64>(size, extent.size)));
        if(count == 0)
        {
            break; // the archive file is shorter than its headers say
        }
        extent.offset += count;
        extent.size -= count;
    }
    return count;
}

void NFileSource::Skip(quint64 size)
{
    while(size > 0)
    {
        if(this->index >= this->extents.size())
        {
            ThrowDamaged();
        }
        NExtent& extent = this->extents[this->index];
        const quint64 count = std::min(size, extent.size);
        extent.offset += count;
        extent.size -= count;
        size -= count;
        if(extent.size == 0)
        {
            this->index++;
        }
    }
}

bool NFileSource::IsReady() const
{
    return true;
}

}
