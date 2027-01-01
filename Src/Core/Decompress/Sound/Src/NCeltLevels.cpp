#include "NCeltLevels.h"

namespace NoAdZip
{

namespace
{

// How likely 0 is for each band, and how fast larger numbers become less likely
struct NChance
{
    quint8 zero = 0;
    quint8 fall = 0;
};

// For each size of the blocks: for packets that use the one before, and for the ones that do not
constexpr std::array<std::array<std::array<NChance, NCeltLevels::BAND_COUNT>, 2>, 4> CHANCES{ {
    { {
        { { { 72, 127 }, { 65, 129 }, { 66, 128 }, { 65, 128 }, { 64, 128 }, { 62, 128 }, { 64, 128 }, { 64, 128 }, { 92, 78 }, { 92, 79 }, { 92, 78 }, { 90, 79 }, { 116, 41 }, { 115, 40 }, { 114, 40 }, { 132, 26 }, { 132, 26 }, { 145, 17 }, { 161, 12 }, { 176, 10 }, { 177, 11 } } },
        { { { 24, 179 }, { 48, 138 }, { 54, 135 }, { 54, 132 }, { 53, 134 }, { 56, 133 }, { 55, 132 }, { 55, 132 }, { 61, 114 }, { 70, 96 }, { 74, 88 }, { 75, 88 }, { 87, 74 }, { 89, 66 }, { 91, 67 }, { 100, 59 }, { 108, 50 }, { 120, 40 }, { 122, 37 }, { 97, 43 }, { 78, 50 } } },
    } },
    { {
        { { { 83, 78 }, { 84, 81 }, { 88, 75 }, { 86, 74 }, { 87, 71 }, { 90, 73 }, { 93, 74 }, { 93, 74 }, { 109, 40 }, { 114, 36 }, { 117, 34 }, { 117, 34 }, { 143, 17 }, { 145, 18 }, { 146, 19 }, { 162, 12 }, { 165, 10 }, { 178, 7 }, { 189, 6 }, { 190, 8 }, { 177, 9 } } },
        { { { 23, 178 }, { 54, 115 }, { 63, 102 }, { 66, 98 }, { 69, 99 }, { 74, 89 }, { 71, 91 }, { 73, 91 }, { 78, 89 }, { 86, 80 }, { 92, 66 }, { 93, 64 }, { 102, 59 }, { 103, 60 }, { 104, 60 }, { 117, 52 }, { 123, 44 }, { 138, 35 }, { 133, 31 }, { 97, 38 }, { 77, 45 } } },
    } },
    { {
        { { { 61, 90 }, { 93, 60 }, { 105, 42 }, { 107, 41 }, { 110, 45 }, { 116, 38 }, { 113, 38 }, { 112, 38 }, { 124, 26 }, { 132, 27 }, { 136, 19 }, { 140, 20 }, { 155, 14 }, { 159, 16 }, { 158, 18 }, { 170, 13 }, { 177, 10 }, { 187, 8 }, { 192, 6 }, { 175, 9 }, { 159, 10 } } },
        { { { 21, 178 }, { 59, 110 }, { 71, 86 }, { 75, 85 }, { 84, 83 }, { 91, 66 }, { 88, 73 }, { 87, 72 }, { 92, 75 }, { 98, 72 }, { 105, 58 }, { 107, 54 }, { 115, 52 }, { 114, 55 }, { 112, 56 }, { 129, 51 }, { 132, 40 }, { 150, 33 }, { 140, 29 }, { 98, 35 }, { 77, 42 } } },
    } },
    { {
        { { { 42, 121 }, { 96, 66 }, { 108, 43 }, { 111, 40 }, { 117, 44 }, { 123, 32 }, { 120, 36 }, { 119, 33 }, { 127, 33 }, { 134, 34 }, { 139, 21 }, { 147, 23 }, { 152, 20 }, { 158, 25 }, { 154, 26 }, { 166, 21 }, { 173, 16 }, { 184, 13 }, { 184, 10 }, { 150, 13 }, { 139, 15 } } },
        { { { 22, 178 }, { 63, 114 }, { 74, 82 }, { 84, 83 }, { 92, 82 }, { 103, 62 }, { 96, 72 }, { 96, 67 }, { 101, 73 }, { 107, 72 }, { 113, 55 }, { 118, 52 }, { 125, 52 }, { 118, 52 }, { 117, 55 }, { 135, 49 }, { 137, 39 }, { 157, 32 }, { 145, 29 }, { 97, 33 }, { 77, 40 } } },
    } },
} };

}

float NCeltLevels::GetMean(size_t band)
{
    static constexpr std::array<float, BAND_COUNT> MEANS{ 6.4375F, 6.25F, 5.75F, 5.3125F, 5.0625F, 4.8125F, 4.5F, 4.375F, 4.875F, 4.6875F, 4.5625F, 4.4375F, 4.875F, 4.625F, 4.3125F, 4.5F, 4.375F, 4.625F, 4.75F, 4.4375F, 3.75F };
    return MEANS[band];
}

int NCeltLevels::CodeCoarse(NOpusCoder& coder, const NCeltBudget::NFrame& frame, bool isFresh, const NWish& wish)
{
    constexpr float ONE = 32768;
    static constexpr std::array<float, 4> OLD_PARTS{ 29440 / ONE, 26112 / ONE, 21248 / ONE, 16384 / ONE };
    static constexpr std::array<float, 4> LOWER_PARTS{ 30147 / ONE, 22282 / ONE, 12124 / ONE, 6554 / ONE };
    constexpr float FRESH_PART = 4915 / ONE;
    const float oldPart = isFresh ? 0 : OLD_PARTS[frame.sizePower];
    const float lowerPart = isFresh ? FRESH_PART : LOWER_PARTS[frame.sizePower];
    const int end = static_cast<int>(coder.GetSize() * 8);
    std::array<float, 2> lower{};
    int lost = 0;
    for(size_t band = frame.start; band < frame.end; band++)
    {
        for(size_t channel = 0; channel < static_cast<size_t>(frame.channels); channel++)
        {
            constexpr float LOWEST = -9;
            float& value = this->values[channel][band];
            const float expected = oldPart * std::max(LOWEST, value) + lower[channel];
            const int left = end - coder.GetPosition();
            int step = 0;
            if(coder.IsWriting())
            {
                const float wanted = wish.values[channel][band];
                step = static_cast<int>(std::floor(wanted - expected + 0.5F));
                const float deepest = std::max(SILENCE, value) - wish.deepest;
                if(step < 0 && wanted < deepest)
                {
                    step = std::min(0, step + static_cast<int>(deepest - wanted));
                }
                // The other bands also need some bits.
                constexpr int FEW = 24;
                constexpr int VERY_FEW = 16;
                const int spare = left - 3 * frame.channels * static_cast<int>(frame.end - band);
                const int old = step;
                step = band > frame.start && spare < FEW ? std::min(1, step) : step;
                step = band > frame.start && spare < VERY_FEW ? std::max(-1, step) : step;
                lost += std::abs(old - step);
            }
            constexpr int LAPLACE_BITS = 15;
            if(left >= LAPLACE_BITS)
            {
                const NChance& chance = CHANCES[frame.sizePower][isFresh ? 1 : 0][band];
                step = coder.CodeLaplace(step, quint32{ chance.zero } << 7, chance.fall << 6);
            }
            else if(left >= 2)
            {
                static constexpr std::array<quint8, 3> TABLE{ 2, 1, 0 }; // 0, -1, 1
                step = std::clamp(step, -1, 1);
                const size_t symbol = coder.CodeSymbol(step < 0 ? 1 : static_cast<size_t>(step) * 2, TABLE, 2);
                step = symbol == 1 ? -1 : static_cast<int>(symbol / 2);
            }
            else if(left >= 1)
            {
                step = coder.CodeFlag(step < 0, 1) ? -1 : 0;
            }
            else
            {
                step = -1;
            }
            value = expected + static_cast<float>(step);
            lower[channel] += static_cast<float>(step) * (1 - lowerPart);
        }
    }
    return lost;
}

void NCeltLevels::CodeFine(NOpusCoder& coder, const NCeltBudget::NFrame& frame, const NCeltBudget& budget, const NWish& wish)
{
    for(size_t band = frame.start; band < frame.end; band++)
    {
        const int bits = budget.fine[band];
        for(size_t channel = 0; channel < static_cast<size_t>(frame.channels) && bits > 0; channel++)
        {
            float& value = this->values[channel][band];
            const int count = 1 << bits;
            const int wanted = static_cast<int>(std::floor((wish.values[channel][band] - value + 0.5F) * static_cast<float>(count)));
            const quint32 step = coder.CodeBits(static_cast<quint32>(std::clamp(wanted, 0, count - 1)), static_cast<unsigned>(bits));
            value += (static_cast<float>(step) + 0.5F) / static_cast<float>(count) - 0.5F;
        }
    }
}

void NCeltLevels::CodeRest(NOpusCoder& coder, const NCeltBudget::NFrame& frame, const NCeltBudget& budget, const NWish& wish)
{
    int left = static_cast<int>(coder.GetSize() * 8) - coder.GetPosition();
    for(const bool isLate : { false, true })
    {
        for(size_t band = frame.start; band < frame.end && left >= frame.channels; band++)
        {
            if(budget.fine[band] >= NCeltBudget::MAX_FINE_BITS || budget.isLate[band] != isLate)
            {
                continue;
            }
            for(size_t channel = 0; channel < static_cast<size_t>(frame.channels); channel++)
            {
                float& value = this->values[channel][band];
                const bool isMore = coder.CodeBits(wish.values[channel][band] >= value ? 1 : 0, 1) != 0;
                value += (isMore ? 0.25F : -0.25F) / static_cast<float>(1 << budget.fine[band]);
                left--;
            }
        }
    }
}

}
