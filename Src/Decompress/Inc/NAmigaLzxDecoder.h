#pragma once

#include "NLsbBitReader.h"
#include "NLsbHuffmanTable.h"
#include "NWindowDecoder.h"

namespace NoAdZip
{

// LZX as in the archives of the Amiga. The variant in cabinet files came later and differs in many details.
class NAmigaLzxDecoder final : public NWindowDecoder
{
public:
    NAmigaLzxDecoder(NSourcePtr source, quint64 size);

protected:
    void Decode() override;

private:
    static constexpr size_t BYTE_VALUES = 256;
    static constexpr size_t MAIN_SYMBOLS = 768;

    void ReadBlockHeader();
    void ReadLengths(std::span<quint8> lengths, bool isForBytes);

    NInputPtr input;
    NLsbBitReader bits;
    quint64 leftSize;
    size_t blockLeft = 0;
    bool isAligned = false; // the lowest bits of the distances have their own code
    bool hasTable = false;
    size_t lastDistance = 1;
    std::array<quint8, MAIN_SYMBOLS> mainLengths{};
    NLsbHuffmanTable mainTable;
    NLsbHuffmanTable alignedTable;
};

}
