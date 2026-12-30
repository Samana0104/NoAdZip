#pragma once

#include "NLsbBitReader.h"
#include "NWindowDecoder.h"

namespace NoAdZip
{

// The Huffman codes of SQ and ARC. The data starts with the tree.
class NSqueezeDecoder final : public NWindowDecoder
{
public:
    explicit NSqueezeDecoder(NInputPtr input);

protected:
    void Decode() override;

private:
    using NNode = std::array<qint16, 2>;

    NInputPtr input;
    NLsbBitReader bits;
    std::vector<NNode> nodes; // empty until the tree was read
};

}
