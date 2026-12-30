#pragma once

#include "NLsbBitReader.h"
#include "NWindowDecoder.h"

namespace NoAdZip
{

// The Shrink method of zip: LZW where the unused part of the dictionary is cleared now and then.
class NShrinkDecoder final : public NWindowDecoder
{
public:
    NShrinkDecoder(NInputPtr input, quint64 size);

protected:
    void Decode() override;

private:
    static constexpr unsigned MAX_BITS = 13;
    static constexpr size_t MAX_CODES = size_t{ 1 } << MAX_BITS;

    void ReadControl();
    void ClearLeaves();
    // Writes the string of a code. Returns its first byte.
    quint8 WriteString(quint32 code);
    void AddCode(quint8 lastByte);

    NInputPtr input;
    NLsbBitReader bits;
    quint64 leftSize;
    unsigned codeBits = 9;
    std::optional<quint32> previousCode;
    quint32 lastNewCode;
    std::array<quint16, MAX_CODES> prefixes;
    std::array<quint8, MAX_CODES> suffixes{};
};

}
