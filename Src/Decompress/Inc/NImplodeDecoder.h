#pragma once

#include "NLsbBitReader.h"
#include "NLsbHuffmanTable.h"
#include "NWindowDecoder.h"

namespace NoAdZip
{

// The Implode method of zip, which came before Deflate
class NImplodeDecoder final : public NWindowDecoder
{
public:
    NImplodeDecoder(NInputPtr input, bool hasLargeWindow, bool hasLiteralCode, quint64 size);

protected:
    void Decode() override;

private:
    void ReadTable(NLsbHuffmanTable& table, size_t symbolCount);

    NInputPtr input;
    NLsbBitReader bits;
    unsigned lowDistanceBits;
    bool hasLiteralCode;
    quint64 leftSize;
    bool hasTables = false;
    NLsbHuffmanTable literalTable;
    NLsbHuffmanTable lengthTable;
    NLsbHuffmanTable distanceTable;
};

}
