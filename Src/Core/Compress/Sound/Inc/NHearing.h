#pragma once

#include <QtTypes>

namespace NoAdZip
{

// Says how much noise nobody hears next to a sound. Encoders that lose a part of the sound use it for the spectrum of a short piece.
class NHearing final
{
public:
    // edges: where the bands start, and the end of the last one, in values of the spectrum
    // valueCount: of a spectrum that reaches up to half the rate
    // power: what the square of a value has to be multiplied with. Then the sum for the loudest wave is 1/2.
    NHearing(quint32 rate, size_t valueCount, float power, std::vector<size_t> edges);

    // Returns the sum of the squares of the noise that each band can have.
    [[nodiscard]] std::vector<float> GetLimits(std::span<const float> spectrum) const;
    // How many bits the bands need, if the noise is not more than that. Only good for comparing
    [[nodiscard]] float GetNeed(std::span<const float> spectrum, std::span<const float> limits) const;
    [[nodiscard]] const std::vector<size_t>& GetEdges() const;

    // Bark, where each number stands for a band of the ear
    [[nodiscard]] static double GetBark(double frequency);
    // The quietest wave that can be heard, as its power
    [[nodiscard]] static double GetQuiet(double frequency);
    // The highest tone that is worth its bits. bitrate: in 1000 bits for each second of one channel
    [[nodiscard]] static double GetHighestTone(double bitrate);

private:
    struct NBand
    {
        double bark = 0;
        float quiet = 0; // what nobody hears even without other sound
    };

    // 0 for noise, and 1 for a clear tone
    [[nodiscard]] static float GetTone(std::span<const float> spectrum, size_t start, size_t end);

    std::vector<size_t> edges;
    std::vector<NBand> bands;
    std::vector<float> up;   // what is left of the limit of a band in the next higher one
    std::vector<float> down; // and the other way round
};

}
