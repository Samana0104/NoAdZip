#pragma once

#include "NHuffmanTable.h"
#include "NMsbBitReader.h"
#include "NWindowDecoder.h"

namespace NoAdZip
{

// The usual method of StuffIt (13): matches and Huffman codes that are fixed for the whole file
class NStuffItDecoder final : public NWindowDecoder
{
public:
    // size: of the unpacked data
    NStuffItDecoder(NSourcePtr packed, quint64 size);

protected:
    void Decode() override;

private:
    static constexpr size_t SYMBOLS = 321; // bytes, match lengths, and the end
    static constexpr size_t MAX_OFFSET_SYMBOLS = 17;
    static constexpr unsigned MAX_CODE_BITS = 32;

    using NSymbolTable = NHuffmanTable<SYMBOLS, 11, MAX_CODE_BITS>;

    void ReadHeader();
    void ReadLengths(std::span<quint8> lengths);
    // Numbers are stored from the lowest bit.
    [[nodiscard]] quint32 ReadNumber(unsigned size);

    NInputPtr input; // with the bits of each byte turned around, so that codes start at the highest bit
    NMsbBitReader bits;
    quint64 leftSize;
    bool hasHeader = false;
    bool isAfterMatch = false;
    std::array<NSymbolTable, 2> symbolTables; // after bytes, and after matches
    NHuffmanTable<MAX_OFFSET_SYMBOLS, 8, MAX_CODE_BITS> offsetTable;
};

}
