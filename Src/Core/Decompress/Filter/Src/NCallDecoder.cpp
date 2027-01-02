#include "NCallDecoder.h"

#include <QtEndian>

namespace NoAdZip
{

namespace
{

constexpr quint8 CALL = 0xE8;
constexpr quint8 JUMP = 0xE9;
constexpr size_t CALL_SIZE = 1 + sizeof(quint32);

}

NCallDecoder::NCallDecoder(NByteSource& source, NCallKind kind)
    : source(source)
    , kind(kind)
    , buffer(BLOCK_SIZE)
{
}

size_t NCallDecoder::Read(quint8* out, size_t size)
{
    if(this->readPos == this->dataEnd)
    {
        this->position += static_cast<quint32>(this->dataEnd);
        this->readPos = 0;
        this->dataEnd = this->source.ReadFully(this->buffer.data(), this->buffer.size());
        const std::span data(this->buffer.data(), this->dataEnd);
        if(this->kind == NCallKind::STREAM)
        {
            ConvertStream(data);
        }
        else
        {
            ConvertBlock(data);
        }
    }
    const size_t count = std::min(size, this->dataEnd - this->readPos);
    std::copy_n(this->buffer.data() + this->readPos, count, out);
    this->readPos += count;
    return count;
}

void NCallDecoder::ConvertStream(std::span<quint8> data)
{
    constexpr unsigned BYTE_BITS = 8;
    for(size_t index = 0; index < data.size(); index++)
    {
        if(this->addressLeft > 0)
        {
            this->address += data[index];
            data[index] = static_cast<quint8>(this->address);
            this->address >>= BYTE_BITS;
            this->addressLeft--;
        }
        else if(data[index] == CALL || data[index] == JUMP)
        {
            this->address = 0U - (this->position + static_cast<quint32>(index + CALL_SIZE));
            this->addressLeft = sizeof(quint32);
        }
    }
}

void NCallDecoder::ConvertBlock(std::span<quint8> data) const
{
    constexpr quint32 LOW_BYTES = 0x00FFFFFF;
    constexpr quint32 HIGH_BYTE = 0xFF000000;
    constexpr quint32 SIGN = 0x00800000;
    size_t index = 0;
    while(index + CALL_SIZE <= data.size())
    {
        if(data[index] != CALL && data[index] != JUMP)
        {
            index++;
            continue;
        }
        quint8* const field = data.data() + index + 1;
        index += CALL_SIZE;
        const quint32 value = qFromLittleEndian<quint32>(field);
        quint32 high = value & HIGH_BYTE;
        if(high == 0 || high == HIGH_BYTE)
        {
            const quint32 low = (value - (this->position + static_cast<quint32>(index))) & LOW_BYTES;
            if(this->kind == NCallKind::SIGNED_BLOCK && (low & SIGN) != 0)
            {
                high ^= HIGH_BYTE;
            }
            qToLittleEndian(high | low, field);
        }
    }
}

}
