#include "NHearing.h"

namespace NoAdZip
{

namespace
{

[[nodiscard]] double FromDecibels(double value)
{
    const double power = std::pow(10.0, value / 10);
    return power;
}

}

double NHearing::GetBark(double frequency)
{
    const double bark = 13 * std::atan(0.00076 * frequency) + 3.5 * std::atan(std::pow(frequency / 7500, 2));
    return bark;
}

double NHearing::GetQuiet(double frequency)
{
    constexpr double LOUDEST = 99; // the sound pressure for a power of 1. Nobody knows how loud the player is.
    constexpr double HIGHEST = 60; // Even very high tones are not free.
    const double thousands = std::max(frequency, 20.0) / 1000;
    const double level = 3.64 * std::pow(thousands, -0.8) - 6.5 * std::exp(-0.6 * std::pow(thousands - 3.3, 2)) + 0.001 * std::pow(thousands, 4);
    const double power = FromDecibels(std::min(level, HIGHEST) - LOUDEST);
    return power;
}

double NHearing::GetHighestTone(double bitrate)
{
    static constexpr std::array<std::pair<double, double>, 7> TONES{ { { 8, 4000 }, { 16, 7000 }, { 32, 11000 }, { 48, 14500 }, { 64, 16500 }, { 96, 19000 }, { 160, 20500 } } };
    double tone = TONES.front().second;
    for(size_t index = 1; index < TONES.size(); index++)
    {
        const auto& [lowRate, lowTone] = TONES[index - 1];
        const auto& [highRate, highTone] = TONES[index];
        if(bitrate > lowRate)
        {
            tone = lowTone + (highTone - lowTone) * (std::min(bitrate, highRate) - lowRate) / (highRate - lowRate);
        }
    }
    return tone;
}

NHearing::NHearing(quint32 rate, size_t valueCount, float power, std::vector<size_t> edges)
    : edges(std::move(edges))
{
    constexpr double UP_LOSS = 15; // decibels for each bark
    constexpr double DOWN_LOSS = 27;
    const double width = rate / 2.0 / static_cast<double>(valueCount); // of a value
    for(size_t band = 0; band + 1 < this->edges.size(); band++)
    {
        const double low = static_cast<double>(this->edges[band]) * width;
        const double high = static_cast<double>(this->edges[band + 1]) * width;
        const double middle = (low + high) / 2;
        const double quiet = std::min({ GetQuiet(low), GetQuiet(middle), GetQuiet(high) });
        this->bands.push_back({ GetBark(middle), static_cast<float>(quiet) / power });
    }
    for(size_t band = 0; band + 1 < this->bands.size(); band++)
    {
        const double distance = this->bands[band + 1].bark - this->bands[band].bark;
        this->up.push_back(static_cast<float>(FromDecibels(-UP_LOSS * distance)));
        this->down.push_back(static_cast<float>(FromDecibels(-DOWN_LOSS * distance)));
    }
}

const std::vector<size_t>& NHearing::GetEdges() const
{
    return this->edges;
}

float NHearing::GetTone(std::span<const float> spectrum, size_t start, size_t end)
{
    // Noise has neighbors of a similar size. A tone is far above the ones around it.
    constexpr size_t MIN_COUNT = 16;
    constexpr float NOISE = 3; // decibels between the two kinds of average
    constexpr float TONE = 16;
    constexpr float NOTHING = 1e-20F;
    const size_t count = end - start;
    if(count < MIN_COUNT)
    {
        const size_t missing = (MIN_COUNT - count + 1) / 2;
        start -= std::min(start, missing);
        end = std::min(spectrum.size(), end + missing);
    }
    float sum = NOTHING;
    float logs = 0;
    size_t used = 0;
    for(size_t index = start; index + 1 < end; index += 2, used++)
    {
        const float pair = spectrum[index] * spectrum[index] + spectrum[index + 1] * spectrum[index + 1] + NOTHING;
        sum += pair;
        logs += std::log2(pair);
    }
    if(used == 0)
    {
        return 0;
    }
    constexpr float DECIBELS = 3.0103F; // for each power of 2
    const float difference = DECIBELS * (std::log2(sum / static_cast<float>(used)) - logs / static_cast<float>(used));
    return std::clamp((difference - NOISE) / (TONE - NOISE), 0.0F, 1.0F);
}

std::vector<float> NHearing::GetLimits(std::span<const float> spectrum) const
{
    constexpr double NOISE_DISTANCE = 11; // decibels between noise and the sound that hides it
    constexpr double TONE_DISTANCE = 26;
    constexpr double LOSS = 0.3;     // for each bark, because the ear is less exact for high tones
    constexpr float STRENGTH = 0.4F; // how much closer the noise of the bands moves
    std::vector<float> limits(this->bands.size());
    std::vector<float> energies(limits.size());
    for(size_t band = 0; band < limits.size(); band++)
    {
        const size_t start = this->edges[band];
        const size_t end = this->edges[band + 1];
        float energy = 0;
        for(size_t index = start; index < end; index++)
        {
            energy += spectrum[index] * spectrum[index];
        }
        const double tone = energy > this->bands[band].quiet ? static_cast<double>(GetTone(spectrum, start, end)) : 0;
        const double distance = tone * TONE_DISTANCE + (1 - tone) * NOISE_DISTANCE - LOSS * this->bands[band].bark;
        energies[band] = energy;
        limits[band] = energy * static_cast<float>(FromDecibels(-distance));
    }
    for(size_t band = 1; band < limits.size(); band++)
    {
        limits[band] = std::max(limits[band], limits[band - 1] * this->up[band - 1]);
    }
    for(size_t band = limits.size() - 1; band > 0; band--)
    {
        limits[band - 1] = std::max(limits[band - 1], limits[band] * this->down[band - 1]);
    }
    // Loud bands hide less than their size says, so the noise of the bands moves closer together.
    float sum = 0;
    float count = 0;
    const auto getWidth = [this](size_t band)
    {
        return static_cast<float>(this->edges[band + 1] - this->edges[band]);
    };
    for(size_t band = 0; band < limits.size(); band++)
    {
        limits[band] = std::max(limits[band], this->bands[band].quiet);
        if(energies[band] > limits[band])
        {
            sum += getWidth(band) * std::log2(limits[band] / getWidth(band));
            count += getWidth(band);
        }
    }
    const float middle = count > 0 ? std::exp2(sum / count) : 0;
    for(size_t band = 0; band < limits.size() && count > 0; band++)
    {
        const float density = limits[band] / getWidth(band);
        limits[band] = std::max(this->bands[band].quiet, limits[band] * std::pow(middle / density, STRENGTH));
    }
    return limits;
}

float NHearing::GetNeed(std::span<const float> spectrum, std::span<const float> limits) const
{
    float need = 0;
    for(size_t band = 0; band < limits.size(); band++)
    {
        const size_t count = this->edges[band + 1] - this->edges[band];
        float energy = 0;
        for(size_t index = this->edges[band]; index < this->edges[band + 1]; index++)
        {
            energy += spectrum[index] * spectrum[index];
        }
        need += energy > limits[band] ? static_cast<float>(count) / 2 * std::log2(1 + energy / limits[band]) : 0;
    }
    return need;
}

}
