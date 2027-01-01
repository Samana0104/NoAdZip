#include "NLsbHuffmanTable.h"

namespace NoAdZip
{

void NLsbHuffmanTable::Build(std::span<const quint8> lengths, bool isInverted)
{
    this->flippedBits = isInverted ? ~quint32{ 0 } : 0;
    this->counts.fill(0);
    for(const quint8 length : lengths)
    {
        this->counts[length]++;
    }
    this->counts[0] = 0;

    std::array<quint32, MAX_BITS + 2> nextCodes{};
    std::array<size_t, MAX_BITS + 2> nextIndexes{};
    quint32 code = 0;
    for(unsigned length = 1; length <= MAX_BITS; length++)
    {
        code = (code + this->counts[length - 1]) << 1;
        nextCodes[length] = code;
        nextIndexes[length + 1] = nextIndexes[length] + this->counts[length];
        if(code + this->counts[length] > (1U << length))
        {
            ThrowDamaged();
        }
    }
    if(isInverted && code + this->counts[MAX_BITS] != (1U << MAX_BITS))
    {
        ThrowDamaged();
    }

    this->fast.fill(NO_ENTRY);
    this->symbols.resize(nextIndexes[MAX_BITS + 1]);
    for(size_t symbol = 0; symbol < lengths.size(); symbol++)
    {
        const unsigned length = lengths[symbol];
        if(length == 0)
        {
            continue;
        }
        this->symbols[nextIndexes[length]++] = static_cast<quint16>(symbol);
        quint32 bits = nextCodes[length]++;
        if(length <= FAST_BITS)
        {
            quint32 reversed = 0;
            for(unsigned bit = 0; bit < length; bit++)
            {
                reversed = (reversed << 1) | (bits & 1);
                bits >>= 1;
            }
            reversed ^= this->flippedBits & ((1U << length) - 1);
            const quint32 entry = (static_cast<quint32>(symbol) << SYMBOL_SHIFT) | length;
            for(size_t index = reversed; index < this->fast.size(); index += size_t{ 1 } << length)
            {
                this->fast[index] = entry;
            }
        }
    }
}

void NLsbHuffmanTable::SetSingle(quint16 symbol)
{
    this->fast.fill(static_cast<quint32>(symbol) << SYMBOL_SHIFT);
}

quint32 NLsbHuffmanTable::DecodeLong(NLsbBitReader& reader) const
{
    quint32 bits = reader.Peek(MAX_BITS) ^ this->flippedBits;
    quint32 code = 0;
    quint32 first = 0; // code of the current length
    size_t index = 0;
    for(unsigned length = 1; length <= MAX_BITS; length++)
    {
        code = (code << 1) | (bits & 1);
        bits >>= 1;
        first = (first + this->counts[length - 1]) << 1;
        index += this->counts[length - 1];
        if(code < first + this->counts[length])
        {
            reader.Drop(length);
            return this->symbols[index + code - first];
        }
    }
    ThrowDamaged();
}

}
