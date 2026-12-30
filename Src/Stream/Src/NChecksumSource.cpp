#include "NChecksumSource.h"

#include "NArchiveError.h"

namespace NoAdZip
{

NChecksumSource::NChecksumSource(NSourcePtr source, quint64 size, std::unique_ptr<NChecksum> checksum)
    : source(std::move(source))
    , leftSize(size)
    , checksum(std::move(checksum))
{
}

size_t NChecksumSource::Read(quint8* out, size_t size)
{
    const size_t count = this->source->Read(out, static_cast<size_t>(std::min<quint64>(size, this->leftSize)));
    this->checksum->Update(out, count);
    this->leftSize -= count;
    if(count > 0 && this->leftSize == 0 && !this->checksum->IsMatch())
    {
        throw NArchiveError(NArchiveErrorKind::CHECKSUM);
    }
    return count;
}

}
