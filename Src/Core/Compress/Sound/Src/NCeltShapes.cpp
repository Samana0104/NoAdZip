#include "NCeltShapes.h"

namespace NoAdZip
{

NCeltShapes::NCeltShapes(NOpusCoder& coder, const NSizes& sizes)
    : NCeltBands(coder)
    , sizes(&sizes)
{
}

// Puts one pulse after the other where it makes the list most similar to the shape. Most of them can be placed at once.
void NCeltShapes::FindPulses(std::span<const float> shape, int sum, std::span<int> pulses) const
{
    constexpr float NOTHING = 1e-15F;
    const size_t size = shape.size();
    std::vector<float> wanted(size);
    std::ranges::transform(shape, wanted.begin(), [](float value)
                           {
                               return std::abs(value);
                           });
    std::ranges::fill(pulses, 0);
    std::vector<float> doubled(size); // twice the pulses
    float product = 0;
    float squares = 0;
    int left = sum;
    if(static_cast<size_t>(sum) > size / 2)
    {
        constexpr float MORE = 0.8F; // never too many, because all numbers are rounded down
        const float total = std::accumulate(wanted.begin(), wanted.end(), 0.0F);
        const bool isValid = total > NOTHING && std::isfinite(total);
        if(!isValid)
        {
            std::ranges::fill(wanted, 0.0F);
            wanted.front() = 1;
        }
        const float scale = (static_cast<float>(sum) + MORE) / (isValid ? total : 1);
        for(size_t index = 0; index < size; index++)
        {
            const int count = std::min(static_cast<int>(scale * wanted[index]), left);
            pulses[index] = count;
            left -= count;
            doubled[index] = static_cast<float>(2 * count);
            squares += static_cast<float>(count) * static_cast<float>(count);
            product += wanted[index] * static_cast<float>(count);
        }
    }
    for(; left > 0; left--)
    {
        size_t best = 0;
        float bestGain = -1;
        float bestSize = 1;
        squares += 1;
        for(size_t index = 0; index < size; index++)
        {
            const float gain = (product + wanted[index]) * (product + wanted[index]);
            const float newSize = squares + doubled[index];
            if(gain * bestSize > bestGain * newSize)
            {
                best = index;
                bestGain = gain;
                bestSize = newSize;
            }
        }
        product += wanted[best];
        squares += doubled[best];
        doubled[best] += 2;
        pulses[best]++;
    }
    for(size_t index = 0; index < size; index++)
    {
        pulses[index] = shape[index] < 0 ? -pulses[index] : pulses[index];
    }
}

int NCeltShapes::FindAngle(std::span<const float> first, std::span<const float> second, bool isStereo) const
{
    constexpr float NOTHING = 1e-15F;
    float firstEnergy = NOTHING;
    float secondEnergy = NOTHING;
    for(size_t index = 0; index < first.size(); index++)
    {
        const float one = isStereo ? (first[index] + second[index]) / 2 : first[index];
        const float other = isStereo ? (first[index] - second[index]) / 2 : second[index];
        firstEnergy += one * one;
        secondEnergy += other * other;
    }
    const float angle = std::atan2(std::sqrt(secondEnergy), std::sqrt(firstEnergy)) / (std::numbers::pi_v<float> / 2);
    return static_cast<int>(std::floor(0.5F + static_cast<float>(FULL_ANGLE) * angle));
}

void NCeltShapes::Join(std::span<float> left, std::span<const float> right, size_t joinedBand) const
{
    constexpr float NOTHING = 1e-15F;
    const float leftSize = (*this->sizes)[0][joinedBand];
    const float rightSize = (*this->sizes)[1][joinedBand];
    const float size = NOTHING + std::hypot(leftSize, rightSize);
    for(size_t index = 0; index < left.size(); index++)
    {
        left[index] = (leftSize * left[index] + rightSize * right[index]) / size;
    }
}

}
