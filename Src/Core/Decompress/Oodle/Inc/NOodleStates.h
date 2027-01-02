#pragma once

#include "NOodleCodes.h"

namespace NoAdZip
{

// Bytes packed with five states that take turns (tANS). Each state stands for a byte and for a part of the next state,
// and the missing bits come from two streams: one from the front, and one from the back.
class NOodleStates final
{
public:
    NOodleStates() = delete;

    static void Unpack(std::span<const quint8> packed, std::span<quint8> out);

private:
    struct NEntry
    {
        quint16 base = 0; // of the next state
        quint8 bits = 0;  // that are added to it
        quint8 symbol = 0;
    };
    struct NWeight
    {
        quint8 symbol = 0;
        unsigned weight = 0;
    };

    [[nodiscard]] static std::vector<NWeight> ReadSparseWeights(NOodleCodes::NBits& bits, unsigned stateBits);
    [[nodiscard]] static std::vector<NWeight> ReadWeights(NOodleCodes::NBits& bits, unsigned stateBits);
    [[nodiscard]] static std::vector<NEntry> MakeTable(const std::vector<NWeight>& weights, unsigned stateBits);
};

}
