#include "NLsbHuffmanTable.h"

namespace NoAdZip
{

namespace
{

quint32 Reverse(quint32 code, unsigned length)
{
    quint32 reversed = 0;
    for(unsigned bit = 0; bit < length; bit++)
    {
        reversed = (reversed << 1) | (code & 1);
        code >>= 1;
    }
    return reversed;
}

}

void NLsbHuffmanTable::Build(std::span<const quint8> lengths, bool isInverted)
{
    std::array<quint32, MAX_BITS + 1> counts{};
    for(const quint8 length : lengths)
    {
        counts[length]++;
    }
    counts[0] = 0;

    std::array<quint32, MAX_BITS + 1> firstCodes{};
    quint32 code = 0;
    unsigned maxLength = 0;
    for(unsigned length = 1; length <= MAX_BITS; length++)
    {
        code = (code + counts[length - 1]) << 1;
        firstCodes[length] = code;
        maxLength = counts[length] > 0 ? length : maxLength;
        if(code + counts[length] > (1U << length))
        {
            ThrowDamaged();
        }
    }
    if(isInverted && code + counts[MAX_BITS] != (1U << MAX_BITS))
    {
        ThrowDamaged();
    }

    // Calls use(symbol, length, bits) with the bits of each code as they are in the data.
    const auto forEachCode = [&](unsigned minLength, const auto& use)
    {
        std::array<quint32, MAX_BITS + 1> nextCodes = firstCodes;
        for(size_t symbol = 0; symbol < lengths.size(); symbol++)
        {
            const unsigned length = lengths[symbol];
            if(length >= minLength)
            {
                const quint32 bits = Reverse(nextCodes[length]++, length) ^ (isInverted ? (1U << length) - 1 : 0);
                use(symbol, length, bits);
            }
        }
    };

    this->more.assign(1, NO_ENTRY); // Codes that do not exist lead here.
    this->fast.fill(LONG_CODE);
    if(maxLength > FAST_BITS)
    {
        // Each second table is as large as the longest code with its start needs.
        std::array<quint8, size_t{ 1 } << FAST_BITS> moreBits{};
        forEachCode(FAST_BITS + 1, [&](size_t, unsigned length, quint32 bits)
                    {
                        quint8& size = moreBits[bits & FAST_MASK];
                        size = std::max(size, static_cast<quint8>(length - FAST_BITS));
                    });
        for(size_t start = 0; start < moreBits.size(); start++)
        {
            if(moreBits[start] > 0)
            {
                this->fast[start] = (static_cast<quint32>(this->more.size()) << SYMBOL_SHIFT) | LONG_CODE | moreBits[start];
                this->more.resize(this->more.size() + (size_t{ 1 } << moreBits[start]), NO_ENTRY);
            }
        }
    }
    forEachCode(1, [&](size_t symbol, unsigned length, quint32 bits)
                {
                    const quint32 entry = (static_cast<quint32>(symbol) << SYMBOL_SHIFT) | length;
                    if(length <= FAST_BITS)
                    {
                        for(size_t index = bits; index < this->fast.size(); index += size_t{ 1 } << length)
                        {
                            this->fast[index] = entry;
                        }
                        return;
                    }
                    const quint32 second = this->fast[bits & FAST_MASK];
                    const size_t size = size_t{ 1 } << (second & LENGTH_MASK);
                    for(size_t index = bits >> FAST_BITS; index < size; index += size_t{ 1 } << (length - FAST_BITS))
                    {
                        this->more[(second >> SYMBOL_SHIFT) + index] = entry;
                    }
                });
}

void NLsbHuffmanTable::SetSingle(quint16 symbol)
{
    this->fast.fill(static_cast<quint32>(symbol) << SYMBOL_SHIFT);
}

}
