#include "NOpusWriter.h"

namespace NoAdZip
{

namespace
{

constexpr unsigned SHIFT = 23; // The next byte starts here. One more bit above it is for what goes to the byte before.
constexpr quint32 BYTE = 0xFF;

}

NOpusWriter::NOpusWriter(size_t size)
    : NOpusCoder(size)
{
    this->range = TOP;
    this->bitCount = CODE_BITS + 1;
}

bool NOpusWriter::IsWriting() const
{
    return true;
}

quint32 NOpusWriter::Find([[maybe_unused]] quint32 total, quint32 start)
{
    return start;
}

void NOpusWriter::Take(quint32 start, quint32 end, quint32 total)
{
    const quint32 step = this->range / total;
    if(start > 0)
    {
        this->low += this->range - step * (total - start);
        this->range = step * (end - start);
    }
    else
    {
        this->range -= step * (total - end);
    }
    while(this->range <= BOTTOM)
    {
        Shift();
        this->range <<= 8;
        this->bitCount += 8;
    }
}

quint32 NOpusWriter::CodeBits(quint32 value, unsigned count)
{
    this->endBits |= quint64{ value } << this->endCount;
    this->endCount += count;
    this->bitCount += static_cast<int>(count);
    for(; this->endCount >= 8; this->endCount -= 8)
    {
        this->endBytes.push_back(static_cast<quint8>(this->endBits));
        this->endBits >>= 8;
    }
    return value;
}

void NOpusWriter::Shrink(size_t newSize)
{
    this->size = newSize;
}

// Takes the highest byte out.
void NOpusWriter::Shift()
{
    AddByte(this->low >> SHIFT);
    this->low = (this->low << 8) & (TOP - 1);
}

// The highest bit of byte belongs to the one before it.
void NOpusWriter::AddByte(quint32 byte)
{
    if(byte == BYTE)
    {
        this->fullCount++;
        return;
    }
    const quint32 carry = byte >> 8;
    if(this->last)
    {
        this->bytes.push_back(static_cast<quint8>(*this->last + carry));
    }
    this->bytes.insert(this->bytes.end(), this->fullCount, static_cast<quint8>(BYTE + carry));
    this->fullCount = 0;
    this->last = byte & BYTE;
}

std::vector<quint8> NOpusWriter::Finish()
{
    // The number in the range that has the most zeros at its end
    int count = std::countl_zero(this->range);
    quint32 mask = (TOP - 1) >> count;
    quint32 end = (this->low + mask) & ~mask;
    if((end | mask) >= this->low + this->range)
    {
        count++;
        mask >>= 1;
        end = (this->low + mask) & ~mask;
    }
    this->low = end;
    for(; count > 0; count -= 8)
    {
        Shift();
    }
    if(this->last || this->fullCount > 0)
    {
        AddByte(0);
    }

    std::vector<quint8> packet(this->size);
    std::copy_n(this->bytes.begin(), std::min(this->bytes.size(), packet.size()), packet.begin());
    std::copy_n(this->endBytes.begin(), std::min(this->endBytes.size(), packet.size()), packet.rbegin());
    if(this->endCount > 0 && this->endBytes.size() < packet.size())
    {
        // These bits can share a byte with the last ones from the other side.
        packet[packet.size() - 1 - this->endBytes.size()] |= static_cast<quint8>(this->endBits);
    }
    return packet;
}

}
