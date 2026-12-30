#pragma once

#include "NLsbBitReader.h"
#include "NWindowDecoder.h"

namespace NoAdZip
{

// The "crushed" files of PAK: LZW that replaces strings which are no longer used
class NCrushDecoder final : public NWindowDecoder
{
public:
    explicit NCrushDecoder(NInputPtr input);

protected:
    void Decode() override;

private:
    static constexpr size_t MAX_CODES = 8192;
    static constexpr quint32 NO_CODE = 0xFFFF;
    static constexpr size_t HISTORY = 500;

    struct NString
    {
        quint32 parent = NO_CODE;
        quint8 last = 0;
    };

    [[nodiscard]] quint32 ReadCode();
    // Chooses how the next code is stored, by the kinds of the last ones.
    void UpdateMode(bool isString);
    void UpdateCodeBits();
    void SetNextGrowth();
    void MarkUsed(quint32 code);
    // Writes the string at the end of the window. Returns its first byte.
    quint8 WriteString(quint32 code);
    void AddString(quint32 parent, quint8 last);

    NInputPtr input;
    NLsbBitReader bits;
    std::array<NString, MAX_CODES> strings{};
    std::array<quint8, MAX_CODES> usage{};
    size_t codeCount;
    unsigned codeBits = 1;
    size_t nextGrowth = 2;
    bool isByteMode = true;
    std::array<bool, HISTORY> history{};
    size_t historyPos = 0;
    size_t stringCount = 0; // in the history
    size_t searchPos;
    quint32 previous = NO_CODE;
};

}
