#pragma once

#include "NArchiveError.h"
#include "NLsbBitReader.h"

namespace NoAdZip
{

// Decodes canonical Huffman codes that are stored from the lowest bit, as in Brotli and in LZX on the Amiga.
// Inflate has its own tables, because its codes also hold lengths and distances.
class NLsbHuffmanTable final
{
public:
    static constexpr unsigned MAX_BITS = 16;

    // lengths holds the code length of each symbol, 0 for unused symbols. Throws DAMAGED if the codes overlap.
    // isInverted: all bits of the codes are flipped, as in the Implode method of zip. Such codes must be complete.
    void Build(std::span<const quint8> lengths, bool isInverted = false);
    // A code with a single symbol that takes no bits
    void SetSingle(quint16 symbol);

    // Uses up to MAX_BITS bits. Call Fill on the reader first.
    [[nodiscard]] inline quint32 Decode(NLsbBitReader& reader) const
    {
        const quint32 entry = this->fast[reader.Peek(FAST_BITS)];
        quint32 symbol = 0;
        if(entry != NO_ENTRY) [[likely]]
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
    static constexpr unsigned FAST_BITS = 9;
    static constexpr unsigned SYMBOL_SHIFT = 8;
    static constexpr quint32 LENGTH_MASK = 0xFF;
    static constexpr quint32 NO_ENTRY = ~quint32{ 0 };

    [[nodiscard]] quint32 DecodeLong(NLsbBitReader& reader) const;

    std::array<quint32, size_t{ 1 } << FAST_BITS> fast{};
    std::array<quint16, MAX_BITS + 1> counts{};
    std::vector<quint16> symbols; // sorted by their codes
    quint32 flippedBits = 0;
};

}
