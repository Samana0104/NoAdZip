#pragma once

#include "NOpusCoder.h"

namespace NoAdZip
{

// How the bits of a packet of Opus are shared out to the bands of the spectrum. The packet hardly says anything about it, so a
// reader and a writer both have to come to this result.
class NCeltBudget final
{
public:
    static constexpr size_t BAND_COUNT = 21;
    static constexpr int MAX_FINE_BITS = 8;

    // Where the bands start, and the end of the last one, for the shortest blocks
    static constexpr std::array<int, BAND_COUNT + 1> EDGES{ 0, 1, 2, 3, 4, 5, 6, 7, 8, 10, 12, 14, 16, 20, 24, 28, 34, 40, 48, 60, 78, 100 };

    using NValues = std::array<int, BAND_COUNT>;

    struct NFrame
    {
        size_t start = 0; // the bands that are stored
        size_t end = BAND_COUNT;
        unsigned sizePower = 0; // The blocks are larger than the shortest ones by 2 to the power of this.
        int channels = 1;
    };
    // What the writer wants. A reader does not need it.
    struct NWish
    {
        size_t intensity = 0;
        bool isDual = false;
        size_t lastEnd = 0;      // what the frame before has used
        size_t end = BAND_COUNT; // Higher bands are not worth their bits.
    };

    NValues shapes{};                      // parts of bits for the shape of each band
    NValues fine{};                        // bits for a better energy of each channel
    std::array<bool, BAND_COUNT> isLate{}; // These bands are the last ones that get what is left.
    size_t end = 0;                        // All bands from here on have no shape.
    size_t intensity = 0;                  // From this band on, both channels have the same shape.
    bool isDual = false;                   // Both channels are stored on their own.
    int rest = 0;                          // parts of bits that the bands can still use

    // limits: the most that each band can use. boosts: what the packet has for some bands. slope: from 0 to 10, where more is
    // better for low tones. total: in parts of bits
    [[nodiscard]] static NCeltBudget Code(NOpusCoder& coder, const NFrame& frame, const NValues& limits, const NValues& boosts, int slope, int total, const NWish& wish);
    [[nodiscard]] static NValues GetLimits(const NFrame& frame);
    // The boosts of all bands. wanted: for writers, how many steps each band should get. total: parts of bits in the packet. The
    // boosts are taken away from it.
    [[nodiscard]] static NValues CodeBoosts(NOpusCoder& coder, const NFrame& frame, const NValues& limits, const NValues& wanted, int& total);
    // Values in a band of each channel
    [[nodiscard]] static int GetWidth(size_t band, unsigned sizePower);
    // The logarithm of the width for the shortest blocks, in parts of a bit
    [[nodiscard]] static int GetWidthBits(size_t band);

private:
    struct NReserve
    {
        int end = 0; // for the place where the shapes end
        int intensity = 0;
        int dual = 0;
    };

    void FindEnd(NOpusCoder& coder, const NFrame& frame, const NValues& least, size_t lastBoost, int& total, int& used, NReserve& reserve, const NWish& wish);
    void Split(const NFrame& frame, const NValues& limits);
};

}
