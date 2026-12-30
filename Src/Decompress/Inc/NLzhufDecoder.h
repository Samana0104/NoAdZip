#pragma once

#include "NHuffmanTable.h"
#include "NMsbBitReader.h"
#include "NWindowDecoder.h"

namespace NoAdZip
{

// The first format of LHA (lh1). Its Huffman code changes after every symbol, so the data has no tables.
class NLzhufDecoder final : public NWindowDecoder
{
public:
    // size: of the unpacked data
    NLzhufDecoder(NInputPtr input, quint64 size);

protected:
    void Decode() override;

private:
    static constexpr size_t SYMBOL_COUNT = 256 + 58;           // bytes and the match lengths 3 to 60
    static constexpr size_t NODE_COUNT = 2 * SYMBOL_COUNT - 1; // of the tree
    static constexpr size_t ROOT = NODE_COUNT - 1;
    static constexpr size_t OFFSET_SYMBOLS = 64;

    [[nodiscard]] quint32 DecodeSymbol();
    // Counts a symbol. The nodes stay sorted by their frequency.
    void Update(quint32 symbol);
    // Halves all frequencies and builds the tree again.
    void Rebuild();
    void SetChild(size_t node, quint16 child);

    NInputPtr input;
    NMsbBitReader bits;
    quint64 leftSize;
    NHuffmanTable<OFFSET_SYMBOLS, 8, 8> offsetTable;
    std::array<quint32, NODE_COUNT + 1> frequencies{};        // the last one is larger than all others
    std::array<quint16, NODE_COUNT> children{};               // the first of two nodes, or NODE_COUNT + symbol
    std::array<quint16, NODE_COUNT + SYMBOL_COUNT> parents{}; // of the nodes and of the symbols
};

}
