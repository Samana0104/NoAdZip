#pragma once

#include "NMsbBitReader.h"

namespace NoAdZip
{

// The Huffman codes of ACE. Which code belongs to which symbol depends on how the original program sorted them.
class NAceCodes final
{
public:
    // Reads the lengths of the codes. maxBits: of a code, at most MAX_BITS
    void Read(NMsbBitReader& reader, unsigned maxBits, size_t maxSymbols);

    // Uses up to MAX_BITS bits. Call Fill on the reader first.
    [[nodiscard]] inline quint32 Decode(NMsbBitReader& reader) const
    {
        const quint32 entry = this->table[reader.Peek(this->tableBits)];
        if(entry == 0) [[unlikely]]
        {
            ThrowInvalid();
        }
        reader.Drop(entry & LENGTH_MASK);
        return entry >> SYMBOL_SHIFT;
    }

private:
    static constexpr unsigned MAX_BITS = 11;
    static constexpr unsigned SYMBOL_SHIFT = 8;
    static constexpr quint32 LENGTH_MASK = 0xFF;

    [[noreturn]] static void ThrowInvalid();
    void Build(std::span<quint8> lengths, unsigned maxBits);

    std::array<quint32, size_t{ 1 } << MAX_BITS> table{};
    unsigned tableBits = 1;
};

}
