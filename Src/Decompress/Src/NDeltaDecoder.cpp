#include "NDeltaDecoder.h"

#include "NArchiveError.h"

namespace NoAdZip
{

NDeltaDecoder::NDeltaDecoder(NSourcePtr source, quint32 distance)
    : source(std::move(source))
    , distance(distance)
{
    if(distance < 1 || distance > MAX_DISTANCE)
    {
        ThrowDamaged();
    }
}

size_t NDeltaDecoder::Read(quint8* out, size_t size)
{
    const size_t count = this->source->Read(out, size);
    for(size_t index = 0; index < count; index++)
    {
        quint8& previous = this->history[this->position];
        previous = static_cast<quint8>(previous + out[index]);
        out[index] = previous;
        this->position = this->position + 1 == this->distance ? 0 : this->position + 1;
    }
    return count;
}

}
