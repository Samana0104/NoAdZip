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
        const quint32 bits = reader.Peek(MAX_BITS);
        quint32 entry = this->fast[bits & FAST_MASK];
        if(entry & LONG_CODE) [[unlikely]]
        {
            // The entry says where the second table starts and how many more bits choose the place in it.
            const quint32 place = (bits >> FAST_BITS) & ((1U << (entry & LENGTH_MASK)) - 1);
            entry = this->more[(entry >> SYMBOL_SHIFT) + place];
            if(entry == NO_ENTRY) [[unlikely]]
            {
                ThrowDamaged();
            }
        }
        reader.Drop(entry & LENGTH_MASK);
        const quint32 symbol = entry >> SYMBOL_SHIFT;
        return symbol;
    }

private:
    static constexpr unsigned FAST_BITS = 10;
    static constexpr quint32 FAST_MASK = (1U << FAST_BITS) - 1;
    static constexpr unsigned SYMBOL_SHIFT = 8;
    static constexpr quint32 LENGTH_MASK = 0x1F;
    static constexpr quint32 LONG_CODE = 0x80;
    static constexpr quint32 NO_ENTRY = ~quint32{ 0 };

    // Bits 0-4 hold the length of the code, and the symbol starts at bit 8.
    std::array<quint32, size_t{ 1 } << FAST_BITS> fast{};
    std::vector<quint32> more; // second tables for codes that are longer than FAST_BITS
};

}
