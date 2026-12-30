#pragma once

#include "NRangeDecoder.h"

namespace NoAdZip
{

// The BCJ2 filter of 7z: x86 code split into four streams
class NBcj2Decoder final : public NByteSource
{
public:
    NBcj2Decoder(NSourcePtr mainSource, NSourcePtr callSource, NSourcePtr jumpSource, NSourcePtr rangeSource);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    static constexpr size_t PROB_COUNT = 2 + 256;

    [[nodiscard]] bool IsAddressMoved(quint8 opcode, quint8 before);

    NInputBuffer main;
    NInputBuffer calls;
    NInputBuffer jumps;
    NInputBuffer rangeInput;
    NRangeDecoder range;
    std::array<NRangeDecoder::NProb, PROB_COUNT> probs;
    std::array<quint8, sizeof(quint32)> address{}; // converted address that is not written yet
    size_t addressLeft = 0;
    quint32 position = 0;
    quint8 previous = 0;
    bool isStarted = false;
};

}
