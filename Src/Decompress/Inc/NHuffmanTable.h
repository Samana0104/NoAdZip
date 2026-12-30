#pragma once

#include "NArchiveError.h"
#include "NMsbBitReader.h"

namespace NoAdZip
{

// Decodes canonical Huffman codes that are stored from the highest bit, as in BZip2, LZH, LZX, and RAR.
// Codes up to FAST_BITS bits need one table lookup.
template <size_t MAX_SYMBOLS, unsigned FAST_BITS = 10, unsigned MAX_BITS = 20>
    requires(MAX_SYMBOLS <= 0x10000 && FAST_BITS <= MAX_BITS && MAX_BITS <= 32)
class NHuffmanTable final
{
public:
    // lengths holds the code length of each symbol, 0 for unused symbols.
    // Throws DAMAGED if the codes overlap. Unused codes are allowed here and throw when they appear in the data.
    void Build(const quint8* lengths, size_t symbolCount)
    {
        std::array<quint32, MAX_BITS + 2> counts{};
        for(size_t symbol = 0; symbol < symbolCount; symbol++)
        {
            counts[lengths[symbol]]++;
        }
        counts[0] = 0;

        // limits[n]: the first code longer than n bits, moved up to bit 31
        std::array<quint32, MAX_BITS + 2> nextIndex{};
        quint64 code = 0;
        quint32 index = 0;
        for(unsigned length = 1; length <= MAX_BITS; length++)
        {
            nextIndex[length] = index;
            this->firstCodes[length] = static_cast<quint32>(code >> (32 - length));
            this->firstIndexes[length] = index;
            code += static_cast<quint64>(counts[length]) << (32 - length);
            index += counts[length];
            this->limits[length] = code;
        }
        if(code > (1ULL << 32))
        {
            ThrowDamaged();
        }

        for(size_t symbol = 0; symbol < symbolCount; symbol++)
        {
            if(lengths[symbol] > 0)
            {
                this->symbols[nextIndex[lengths[symbol]]++] = static_cast<quint16>(symbol);
            }
        }

        this->fast.fill(0);
        size_t slot = 0;
        for(unsigned length = 1; length <= FAST_BITS; length++)
        {
            for(quint32 position = this->firstIndexes[length]; position < nextIndex[length]; position++)
            {
                const quint32 entry = (static_cast<quint32>(this->symbols[position]) << SYMBOL_SHIFT) | length;
                const size_t repeat = size_t{ 1 } << (FAST_BITS - length);
                std::fill_n(this->fast.begin() + static_cast<ptrdiff_t>(slot), repeat, entry);
                slot += repeat;
            }
        }
    }

    // Uses up to MAX_BITS bits. Call Fill on the reader first.
    template <typename TReader>
    [[nodiscard]] inline quint32 Decode(TReader& reader) const
    {
        const quint32 entry = this->fast[reader.Peek(FAST_BITS)];
        quint32 symbol = 0;
        if(entry != 0) [[likely]]
        {
            reader.Drop(entry & LENGTH_MASK);
            symbol = entry >> SYMBOL_SHIFT;
        }
        else
        {
            symbol = DecodeLong(reader);
        }
        return symbol;
    }

private:
    static constexpr unsigned SYMBOL_SHIFT = 8;
    static constexpr quint32 LENGTH_MASK = 0xFF;

    template <typename TReader>
    [[gnu::noinline]] quint32 DecodeLong(TReader& reader) const
    {
        const quint32 bits = reader.Peek(32);
        unsigned length = FAST_BITS + 1;
        while(length <= MAX_BITS && bits >= this->limits[length])
        {
            length++;
        }
        if(length > MAX_BITS)
        {
            ThrowDamaged();
        }
        const quint32 code = bits >> (32 - length);
        reader.Drop(length);
        return this->symbols[this->firstIndexes[length] + code - this->firstCodes[length]];
    }

    std::array<quint32, size_t{ 1 } << FAST_BITS> fast{};
    std::array<quint64, MAX_BITS + 1> limits{};
    std::array<quint32, MAX_BITS + 1> firstCodes{};
    std::array<quint32, MAX_BITS + 1> firstIndexes{};
    std::array<quint16, MAX_SYMBOLS> symbols{};
};

}
