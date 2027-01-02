#include "NSmallFeedbackSource.h"

#include <QtEndian>

namespace NoAdZip
{

NSmallFeedbackSource::NSmallFeedbackSource(NSourcePtr source, std::shared_ptr<const NSmallCipher> cipher, const quint64 startBlock)
    : source(std::move(source))
    , cipher(std::move(cipher))
    , previous(startBlock)
{
}

size_t NSmallFeedbackSource::Read(quint8* out, const size_t size)
{
    const size_t count = this->source->Read(out, size);
    for(size_t index = 0; index < count; index++)
    {
        if(this->maskPos == this->mask.size())
        {
            qToBigEndian(this->cipher->Encrypt(this->previous), this->mask.data());
            this->maskPos = 0;
        }
        const quint8 encrypted = out[index];
        out[index] = encrypted ^ this->mask[this->maskPos++];
        this->previous = this->previous << 8 | encrypted;
    }
    return count;
}

}
