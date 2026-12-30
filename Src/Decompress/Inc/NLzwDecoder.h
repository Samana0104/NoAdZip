#pragma once

#include "NInputBuffer.h"
#include "NWindowDecoder.h"

namespace NoAdZip
{

struct NLzwStyle
{
    unsigned maxBits = 16;
    bool hasClearCode = true;
    bool hasEndCode = false;
    bool hasGroups = true; // codes come in groups of 8, and the rest of a group is lost when their size changes

    // The third byte of a .Z file
    [[nodiscard]] static NLzwStyle FromCompress(quint8 settings);
};

// The LZW data of the Unix program compress (.Z), after its header. ARC and ZOO use almost the same.
class NLzwDecoder final : public NWindowDecoder
{
public:
    NLzwDecoder(NInputPtr input, const NLzwStyle& style);

protected:
    void Decode() override;

private:
    static constexpr unsigned MIN_BITS = 9;
    static constexpr unsigned MAX_BITS = 16;
    static constexpr size_t MAX_CODES = size_t{ 1 } << MAX_BITS;

    // Returns false at the end of the data.
    [[nodiscard]] bool ReadCode(quint32& code);
    void SkipGroup();

    NInputPtr input;
    NLzwStyle style;
    quint32 firstCode = 0; // after the special ones
    unsigned codeBits = MIN_BITS;
    quint32 nextCode = 0;
    qint32 previousCode = -1;
    quint8 firstByte = 0; // of the previous string
    quint64 bits = 0;
    unsigned bitCount = 0;
    unsigned groupPos = 0;
    std::vector<quint16> prefixes;
    std::vector<quint8> suffixes;
    std::vector<quint32> lengths;
};

}
