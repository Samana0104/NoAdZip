#include "NOpusReader.h"

namespace NoAdZip
{

NOpusReader::NOpusReader(std::span<const quint8> bytes)
    : NOpusCoder(bytes.size())
    , bytes(bytes)
{
    this->bitCount = CODE_BITS + 1 - (CODE_BITS - EXTRA_BITS) / 8 * 8;
    this->range = 1U << EXTRA_BITS;
    this->last = ReadByte();
    this->value = this->range - 1 - (this->last >> (8 - EXTRA_BITS));
    Fill();
}

bool NOpusReader::IsWriting() const
{
    return false;
}

quint32 NOpusReader::Find(quint32 total, [[maybe_unused]] quint32 start)
{
    this->step = this->range / total;
    return total - std::min(this->value / this->step + 1, total);
}

void NOpusReader::Take(quint32 start, quint32 end, quint32 total)
{
    const quint32 behind = this->step * (total - end);
    this->value -= behind;
    this->range = start > 0 ? this->step * (end - start) : this->range - behind;
    Fill();
}

quint32 NOpusReader::CodeBits([[maybe_unused]] quint32 value, unsigned count)
{
    while(this->endCount < count)
    {
        const quint64 byte = this->endPos < this->bytes.size() ? this->bytes[this->bytes.size() - 1 - this->endPos] : 0;
        this->endPos++;
        this->endBits |= byte << this->endCount;
        this->endCount += 8;
    }
    const quint32 found = static_cast<quint32>(this->endBits) & ((1U << count) - 1);
    this->endBits >>= count;
    this->endCount -= count;
    this->bitCount += static_cast<int>(count);
    return found;
}

void NOpusReader::Shorten(size_t count)
{
    this->bytes = this->bytes.first(this->bytes.size() - std::min(count, this->bytes.size()));
    this->size = this->bytes.size();
}

quint32 NOpusReader::ReadByte()
{
    return this->pos < this->bytes.size() ? this->bytes[this->pos++] : 0;
}

void NOpusReader::Fill()
{
    while(this->range <= BOTTOM)
    {
        this->bitCount += 8;
        this->range <<= 8;
        const quint32 before = this->last;
        this->last = ReadByte();
        const quint32 bits = (before << 8 | this->last) >> (8 - EXTRA_BITS) & 0xFF;
        this->value = ((this->value << 8) + (0xFF - bits)) & (TOP - 1);
    }
}

}
