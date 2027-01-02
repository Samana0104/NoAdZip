#pragma once

#include "NOodleInput.h"

namespace NoAdZip
{

// The lists of symbols that come before packed bytes: which ones are used, and how often
class NOodleCodes final
{
public:
    using NBits = NOodleBits<false>;

    // Symbols that follow each other
    struct NRun
    {
        unsigned first = 0;
        unsigned count = 0;
    };

    NOodleCodes() = delete;

    // How many numbers about the gaps between the runs follow. Uses fewer bits for the smaller numbers.
    [[nodiscard]] static unsigned ReadGapCount(NBits& bits, unsigned symbolCount);
    // gaps: the numbers about the gaps
    [[nodiscard]] static std::vector<NRun> ReadRuns(NBits& bits, unsigned symbolCount, std::span<const quint8> gaps);

    // Turns 0, 1, 2, 3, 4 into 0, -1, 1, -2, 2.
    [[nodiscard]] static constexpr int ToSigned(unsigned value)
    {
        return (value & 1) != 0 ? -static_cast<int>(value >> 1) - 1 : static_cast<int>(value >> 1);
    }
};

}
