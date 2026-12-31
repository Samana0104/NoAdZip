#pragma once

#include "NMsbBitReader.h"
#include "NWindowDecoder.h"

namespace NoAdZip
{

// The fastest method of ARJ (4), which has no Huffman codes
class NArjFastDecoder final : public NWindowDecoder
{
public:
    NArjFastDecoder(NInputPtr input, size_t windowSize, quint64 size);

protected:
    void Decode() override;

private:
    // Reads a number whose size is given by a row of 1 bits in front of it.
    [[nodiscard]] quint32 ReadNumber(unsigned minBits, unsigned maxBits);

    NInputPtr input;
    NMsbBitReader bits;
    quint64 leftSize;
};

}
