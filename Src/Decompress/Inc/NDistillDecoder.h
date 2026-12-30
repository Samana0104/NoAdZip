#pragma once

#include "NLsbBitReader.h"
#include "NWindowDecoder.h"

namespace NoAdZip
{

// The "distilled" files of PAK: matches and bytes with one Huffman tree, which comes first
class NDistillDecoder final : public NWindowDecoder
{
public:
    explicit NDistillDecoder(NInputPtr input);

protected:
    void Decode() override;

private:
    void ReadTree();
    [[nodiscard]] size_t ReadSymbol();
    [[nodiscard]] size_t ReadDistance();

    NInputPtr input;
    NLsbBitReader bits;
    std::vector<quint16> nodes; // pairs of children
    quint64 position = 0;       // in the output
};

}
