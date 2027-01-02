#pragma once

#include "NLzhufTree.h"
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
    NInputPtr input;
    NMsbBitReader bits;
    quint64 leftSize;
    NLzhufTree::NOffsetTable offsetTable;
    NLzhufTree tree;
};

}
