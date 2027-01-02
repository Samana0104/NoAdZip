#pragma once

#include "NHuffmanTable.h"
#include "NMsbBitReader.h"
#include "NWindowDecoder.h"

namespace NoAdZip
{

// The better method of Compact Pro: matches and three Huffman codes for each block. Its data still has run lengths.
class NCompactDecoder final : public NWindowDecoder
{
public:
    // The size is that of the packed data.
    NCompactDecoder(NInputPtr input, quint64 size);

protected:
    void Decode() override;

private:
    static constexpr size_t BYTE_SYMBOLS = 256;
    static constexpr size_t LENGTH_SYMBOLS = 64;
    static constexpr size_t OFFSET_SYMBOLS = 128;
    static constexpr unsigned MAX_CODE_BITS = 15;

    template <size_t SYMBOLS>
    using NTable = NHuffmanTable<SYMBOLS, 10, MAX_CODE_BITS>;

    void ReadBlockHeader();
    template <size_t SYMBOLS>
    void ReadTable(NTable<SYMBOLS>& table);
    void SkipBlockEnd();
    void DecodeSymbol();

    NInputPtr input;
    NMsbBitReader bits;
    quint64 bitSize;
    NTable<BYTE_SYMBOLS> byteTable;
    NTable<LENGTH_SYMBOLS> lengthTable;
    NTable<OFFSET_SYMBOLS> offsetTable;
    quint64 blockStart = 0;
    quint32 blockCost = 0; // of the symbols so far
    bool hasBlock = false;
};

}
