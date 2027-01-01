#pragma once

#include "NBlockEncoder.h"
#include "NMsbBitWriter.h"
#include "NPackLevel.h"

namespace NoAdZip
{

// The Huffman coded formats of LHA (lh5 to lh7), which ARJ and ZOO use too
class NLzhEncoder final : public NBlockEncoder
{
public:
    struct NStyle
    {
        quint32 windowSize = 8 * 1024;
        size_t offsetSymbols = 14;
        unsigned offsetCountBits = 4;
        bool hasEnd = false; // an empty block at the end
    };

    // windowBits: 13 for lh5, 15 for lh6, 16 for lh7
    [[nodiscard]] static NStyle GetStyle(unsigned windowBits);

    NLzhEncoder(NPackLevel level, const NStyle& style);

    [[nodiscard]] size_t GetBlockSize() const override;
    [[nodiscard]] size_t GetHistorySize() const override;
    [[nodiscard]] NOrderedPool::NStep Encode(std::span<const quint8> data, size_t historySize, bool isLast, NByteSink& sink) override;
    void Finish(NByteSink& sink) override;

private:
    NPackLevel level;
    NStyle style;
    NMsbBitWriter bits; // Blocks do not end at whole bytes.
};

}
