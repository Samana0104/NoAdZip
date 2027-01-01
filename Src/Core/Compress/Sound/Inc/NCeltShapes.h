#pragma once

#include "NCeltBands.h"

namespace NoAdZip
{

// Finds the numbers for the shapes of the bands in a packet of Opus.
class NCeltShapes final : public NCeltBands
{
public:
    using NSizes = std::array<std::array<float, BAND_COUNT>, 2>; // how loud each channel is

    NCeltShapes(NOpusCoder& coder, const NSizes& sizes);

protected:
    void FindPulses(std::span<const float> shape, int sum, std::span<int> pulses) const override;
    [[nodiscard]] int FindAngle(std::span<const float> first, std::span<const float> second, bool isStereo) const override;
    void Join(std::span<float> left, std::span<const float> right, size_t joinedBand) const override;

private:
    const NSizes* sizes;
};

}
