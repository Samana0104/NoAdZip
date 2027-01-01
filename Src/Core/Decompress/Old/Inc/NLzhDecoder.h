#pragma once

#include "NLzhCode.h"
#include "NWindowDecoder.h"

namespace NoAdZip
{

// The Huffman coded formats of LHA (lh4 to lh7), which ARJ uses too
class NLzhDecoder final : public NWindowDecoder
{
public:
    // windowBits: 12 to 16. size: of the unpacked data
    NLzhDecoder(NInputPtr input, unsigned windowBits, quint64 size);
    // For ARJ, whose window is not a power of two, and for firmware
    NLzhDecoder(NInputPtr input, size_t windowSize, size_t offsetSymbols, unsigned offsetCountBits, quint64 size);

protected:
    void Decode() override;

private:
    static constexpr size_t CODE_SYMBOLS = 510;  // 256 bytes and the match lengths 3 to 256
    static constexpr size_t LENGTH_SYMBOLS = 19; // for packing the lengths of the codes
    static constexpr size_t MAX_OFFSET_SYMBOLS = 20;

    void ReadBlockHeader();
    void ReadCodeTable();
    void CopyWithSpaces(size_t distance, size_t length);

    NInputPtr input;
    NMsbBitReader bits;
    quint64 leftSize;
    size_t offsetSymbols;
    unsigned offsetCountBits;
    quint32 blockLeft = 0; // symbols
    NLzhCode<LENGTH_SYMBOLS, 8> lengthTable;
    NLzhCode<CODE_SYMBOLS, 12> codeTable;
    NLzhCode<MAX_OFFSET_SYMBOLS, 8> offsetTable;
};

}
