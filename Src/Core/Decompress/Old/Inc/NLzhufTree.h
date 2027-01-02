#pragma once

#include "NHuffmanTable.h"
#include "NMsbBitReader.h"

namespace NoAdZip
{

// A Huffman code that changes after every symbol, and the fixed one for the upper bits of distances that comes with it
class NLzhufTree final
{
public:
    static constexpr size_t SYMBOL_COUNT = 256 + 58; // bytes and the match lengths 3 to 60
    static constexpr size_t OFFSET_SYMBOLS = 64;
    using NOffsetTable = NHuffmanTable<OFFSET_SYMBOLS, 8, 8>;

    NLzhufTree();

    [[nodiscard]] quint32 DecodeSymbol(NMsbBitReader& bits);
    // Short codes for near matches
    static void BuildOffsets(NOffsetTable& table);

private:
    static constexpr size_t NODE_COUNT = 2 * SYMBOL_COUNT - 1;
    static constexpr size_t ROOT = NODE_COUNT - 1;

    // Counts a symbol. The nodes stay sorted by their frequency.
    void Update(quint32 symbol);
    // Halves all frequencies and builds the tree again.
    void Rebuild();
    void SetChild(size_t node, quint16 child);

    std::array<quint32, NODE_COUNT + 1> frequencies{};        // the last one is larger than all others
    std::array<quint16, NODE_COUNT> children{};               // the first of two nodes, or NODE_COUNT + symbol
    std::array<quint16, NODE_COUNT + SYMBOL_COUNT> parents{}; // of the nodes and of the symbols
};

}
