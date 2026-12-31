#include "NX86Encoder.h"

namespace NoAdZip
{

namespace
{

constexpr size_t BUFFER_SIZE = 256 * 1024;

}

NX86Encoder::NX86Encoder(NSourcePtr source)
    : source(std::move(source))
    , buffer(BUFFER_SIZE)
{
}

size_t NX86Encoder::Read(quint8* out, size_t size)
{
    if(this->readPos == this->convertedEnd)
    {
        const size_t leftSize = this->dataEnd - this->convertedEnd;
        std::memmove(this->buffer.data(), this->buffer.data() + this->convertedEnd, leftSize);
        this->dataEnd = leftSize + this->source->ReadFully(this->buffer.data() + leftSize, BUFFER_SIZE - leftSize);
        this->readPos = 0;
        this->convertedEnd = this->filter.Convert(this->buffer.data(), this->dataEnd);
        if(this->dataEnd < BUFFER_SIZE)
        {
            this->convertedEnd = this->dataEnd; // the last few bytes are too short for an instruction
        }
    }
    const size_t count = std::min(size, this->convertedEnd - this->readPos);
    std::memcpy(out, this->buffer.data() + this->readPos, count);
    this->readPos += count;
    return count;
}

}
