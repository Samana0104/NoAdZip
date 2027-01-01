#pragma once

#include <QtTypes>

namespace NoAdZip
{

// Finds how much larger all steps between the numbers of a frame have to be, so that the numbers fit into their bits.
class NStepFinder final
{
public:
    NStepFinder() = delete;

    // count: returns the bits for a growth in quarters of a power of 2. last: what the frame before had, because most are similar
    // Returns the smallest one that fits, or HIGHEST.
    template <typename TCount>
    [[nodiscard]] static int Find(const TCount& count, quint32 wanted, int last)
    {
        constexpr int FIRST_STEP = 4;
        int low = last; // too many bits
        int high = last;
        int step = FIRST_STEP;
        if(count(high) > wanted)
        {
            do
            {
                low = high;
                high = std::min(HIGHEST, high + step);
                step *= 2;
            } while(high < HIGHEST && count(high) > wanted);
        }
        else
        {
            do
            {
                high = low;
                low = std::max(LOWEST, low - step);
                step *= 2;
            } while(low > LOWEST && count(low) <= wanted);
        }
        while(high - low > 1)
        {
            const int middle = low + (high - low) / 2;
            (count(middle) > wanted ? low : high) = middle;
        }
        return high;
    }

    static constexpr int LOWEST = -100;
    static constexpr int HIGHEST = 200;
};

}
