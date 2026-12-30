#include "NEntrySource.h"

#include "NArchiveError.h"
#include "NCrc32.h"

namespace NoAdZip
{

NEntrySource::NEntrySource(NByteSource& source, std::optional<quint64> size, std::optional<quint32> crc)
    : source(source)
    , leftSize(size)
    , expectedCrc(crc)
{
}

void NEntrySource::SetChecksum(std::unique_ptr<NChecksum> newChecksum)
{
    this->checksum = std::move(newChecksum);
}

size_t NEntrySource::Read(quint8* out, size_t size)
{
    if(this->isFinished)
    {
        return 0;
    }

    size_t count = 0;
    if(this->leftSize != 0U)
    {
        const size_t wanted = this->leftSize ? static_cast<size_t>(std::min<quint64>(size, *this->leftSize)) : size;
        count = this->source.Read(out, wanted);
        if(count == 0 && this->leftSize)
        {
            ThrowDamaged();
        }
        if(this->leftSize)
        {
            *this->leftSize -= count;
        }
        if(this->expectedCrc)
        {
            this->crc = NCrc32::Update(this->crc, out, count);
        }
        if(this->checksum)
        {
            this->checksum->Update(out, count);
        }
    }
    // The reader may stop after the last byte, so the check does not wait for the next call.
    if(count == 0 || this->leftSize == 0U)
    {
        this->isFinished = true;
        const bool isCrcWrong = this->expectedCrc && *this->expectedCrc != this->crc;
        if(isCrcWrong || (this->checksum && !this->checksum->IsMatch()))
        {
            throw NArchiveError(NArchiveErrorKind::CHECKSUM);
        }
    }
    return count;
}

void NEntrySource::SkipRest()
{
    if(!this->isFinished && this->leftSize)
    {
        this->source.Skip(*this->leftSize);
    }
    this->isFinished = true;
}

}
