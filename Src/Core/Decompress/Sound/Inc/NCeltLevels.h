#pragma once

#include "NCeltBudget.h"

namespace NoAdZip
{

// The energies of the bands in a packet of Opus, as powers of 2. They come from the packet before, and from the bands below.
class NCeltLevels final
{
public:
    static constexpr size_t BAND_COUNT = NCeltBudget::BAND_COUNT;
    static constexpr float SILENCE = -28;

    using NValues = std::array<std::array<float, BAND_COUNT>, 2>; // of each channel
    // For writers
    struct NWish
    {
        NValues values{};
        float deepest = 16; // how far a band can fall. Large steps need many bits.
    };

    // Whole numbers. isFresh: does not use the packet before. Needs wish only for writers, as all others. Returns how much of the
    // wish had to be left out.
    int CodeCoarse(NOpusCoder& coder, const NCeltBudget::NFrame& frame, bool isFresh, const NWish& wish);
    // The bits that the budget has for it
    void CodeFine(NOpusCoder& coder, const NCeltBudget::NFrame& frame, const NCeltBudget& budget, const NWish& wish);
    // Uses what is left at the end of the packet.
    void CodeRest(NOpusCoder& coder, const NCeltBudget::NFrame& frame, const NCeltBudget& budget, const NWish& wish);

    // The energies of a usual sound, which the values leave out
    [[nodiscard]] static float GetMean(size_t band);

    NValues values{};
};

}
