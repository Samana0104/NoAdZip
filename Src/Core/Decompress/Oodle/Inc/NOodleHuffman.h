#pragma once

#include "NOodleCodes.h"

namespace NoAdZip
{

// Bytes packed with Huffman codes of up to 11 bits. Three or six streams run side by side, and some of them run backwards.
class NOodleHuffman final
{
public:
    NOodleHuffman() = delete;

    // isSplit: two halves with three streams each
    static void Unpack(std::span<const quint8> packed, std::span<quint8> out, bool isSplit);

private:
    static constexpr unsigned MAX_BITS = 11;
    static constexpr size_t TABLE_SIZE = size_t{ 1 } << MAX_BITS;

    struct NEntry
    {
        quint8 symbol = 0;
        quint8 bits = 0;
    };
    using NTable = std::array<NEntry, TABLE_SIZE>;
    // The symbols of each length, in the order of their codes
    using NSymbols = std::array<std::vector<quint8>, MAX_BITS + 1>;

    static void ReadSparseLengths(NOodleCodes::NBits& bits, NSymbols& symbols);
    static void ReadOldLengths(NOodleCodes::NBits& bits, NSymbols& symbols);
    static void ReadLengths(NOodleCodes::NBits& bits, NSymbols& symbols);
    [[nodiscard]] static NTable MakeTable(const NSymbols& symbols);
    static void Decode(const NTable& table, std::span<const quint8> packed, std::span<quint8> out);
};

}
