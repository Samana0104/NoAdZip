#pragma once

#include "NCeltBands.h"
#include "NCeltLevels.h"

namespace NoAdZip
{

// What a writer of Opus chooses for a frame of 20 milliseconds
class NCeltChoices final
{
public:
    static constexpr size_t BAND_COUNT = NCeltBudget::BAND_COUNT;
    static constexpr unsigned SIZE_POWER = 3;
    static constexpr size_t BLOCK_COUNT = size_t{ 1 } << SIZE_POWER; // short ones in a frame

    using NValues = NCeltLevels::NValues;
    using NShapes = std::array<std::span<const float>, 2>; // The second channel can be empty.

    // How sudden the sound of a frame is
    struct NAttack
    {
        bool isSudden = false; // needs short blocks
        float strength = 0;    // 0 up to 1
        size_t channel = 0;    // the one where it is most sudden
    };
    struct NResolutions
    {
        std::array<bool, BAND_COUNT> isChanged{};
        bool isOther = false;
    };
    // Which bands get more bits than usual
    struct NBoosts
    {
        NCeltBudget::NValues steps{};
        int bits = 0;    // parts of bits for all steps
        float depth = 0; // how far the loudest band is above the noise of a CD
        std::array<int, BAND_COUNT> importance{};
        std::array<int, BAND_COUNT> weights{}; // for the spread of the pulses
    };

    NCeltChoices() = delete;

    [[nodiscard]] static NAttack FindAttack(const std::array<std::vector<float>, 2>& sound, size_t channels);
    // Whether the energies are so much higher than the last ones that the blocks should be short
    [[nodiscard]] static bool HasJump(const NValues& levels, const NValues& last, size_t channels);
    [[nodiscard]] static NResolutions FindResolutions(std::span<const float> shapes, bool isTransient, float strength, const std::array<int, BAND_COUNT>& importance, int bytes);
    // levels: of the blocks. longLevels: the same for one long block
    [[nodiscard]] static NBoosts FindBoosts(const NValues& levels, const NValues& longLevels, size_t channels, int bytes);
    // average: remembers the last frames
    [[nodiscard]] static NCeltBands::NSpread FindSpread(const NShapes& shapes, const std::array<int, BAND_COUNT>& weights, NCeltBands::NSpread last, int& average);
    // Whether left and right need less bits than their middle and their difference
    [[nodiscard]] static bool IsDual(const NShapes& shapes);
    // From this band on, both channels should have the same shape. last: what the frame before has used
    [[nodiscard]] static size_t FindIntensity(int bitrate, size_t last);
    // How the bits are shared out between low and high tones. saving: how similar both channels are, which is remembered
    [[nodiscard]] static int FindSlope(const NShapes& shapes, const NValues& levels, size_t intensity, float strength, int bitrate, float& saving);
};

}
