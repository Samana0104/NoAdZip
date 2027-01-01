#include "NCeltChoices.h"

namespace NoAdZip
{

namespace
{

constexpr size_t BAND_COUNT = NCeltChoices::BAND_COUNT;
constexpr unsigned SIZE_POWER = NCeltChoices::SIZE_POWER;
constexpr int FINE = NOpusCoder::FINE;

using NBandValues = std::array<float, BAND_COUNT>;

[[nodiscard]] size_t GetEdge(size_t band)
{
    return static_cast<size_t>(NCeltBudget::EDGES[band]) << SIZE_POWER;
}

[[nodiscard]] std::span<const float> GetBand(std::span<const float> shapes, size_t band)
{
    const std::span<const float> values = shapes.subspan(GetEdge(band), GetEdge(band + 1) - GetEdge(band));
    return values;
}

// The sum of the sizes. It is small if only few values are large, which needs the least bits.
[[nodiscard]] float GetSum(std::span<const float> values, int level, float bias)
{
    const float sum = std::accumulate(values.begin(), values.end(), 0.0F, [](float total, float value)
                                      {
                                          return total + std::abs(value);
                                      });
    return sum * (1 + static_cast<float>(level) * bias);
}

[[nodiscard]] float GetMedian(std::span<const float> values)
{
    std::array<float, 5> sorted{};
    std::ranges::copy(values, sorted.begin());
    const auto end = sorted.begin() + static_cast<ptrdiff_t>(values.size());
    std::sort(sorted.begin(), end);
    return sorted[values.size() / 2];
}

// The noise of a CD in each band
[[nodiscard]] float GetNoise(size_t band)
{
    constexpr float WIDTH_PART = 1.0F / 16;
    constexpr float HIGH_PART = 0.0062F;
    constexpr float BASE = 0.5F + 9 - 16;
    const float place = static_cast<float>(band + 5);
    return WIDTH_PART * static_cast<float>(NCeltBudget::GetWidthBits(band)) + BASE - NCeltLevels::GetMean(band) + HIGH_PART * place * place;
}

// A smooth curve below the energies of the bands
[[nodiscard]] NBandValues GetFloor(const NBandValues& levels)
{
    constexpr float RISE = 1.5F;
    constexpr float FALL = 2;
    constexpr float HALF = 0.5F;
    constexpr size_t REACH = 2;
    NBandValues floor{};
    floor[0] = levels[0];
    size_t last = 0;
    for(size_t band = 1; band < BAND_COUNT; band++)
    {
        last = levels[band] > levels[band - 1] + HALF ? band : last;
        floor[band] = std::min(floor[band - 1] + RISE, levels[band]);
    }
    for(size_t band = last; band > 0; band--)
    {
        floor[band - 1] = std::min({ floor[band - 1], floor[band] + FALL, levels[band - 1] });
    }
    const std::span<const float> all = levels;
    for(size_t band = REACH; band < BAND_COUNT - REACH; band++)
    {
        floor[band] = std::max(floor[band], GetMedian(all.subspan(band - REACH, 2 * REACH + 1)) - 1);
    }
    const float first = GetMedian(all.first(3)) - 1;
    const float end = GetMedian(all.last(3)) - 1;
    for(size_t band = 0; band < REACH; band++)
    {
        floor[band] = std::max(floor[band], first);
        floor[BAND_COUNT - 1 - band] = std::max(floor[BAND_COUNT - 1 - band], end);
    }
    for(size_t band = 0; band < BAND_COUNT; band++)
    {
        floor[band] = std::max(floor[band], GetNoise(band));
    }
    return floor;
}

}

// Compares the loudness of each moment with what the ones around it can hide.
NCeltChoices::NAttack NCeltChoices::FindAttack(const std::array<std::vector<float>, 2>& sound, size_t channels)
{
    // About 6 * 64 / index
    static constexpr std::array<quint8, 128> INVERSE{ 255, 255, 156, 110, 86, 70, 59, 51, 45, 40, 37, 33, 31, 28, 26, 25, 23, 22, 21, 20, 19, 18, 17, 16, 16, 15, 15, 14, 13, 13, 12, 12, 12, 12, 11, 11, 11, 10, 10, 10, 9, 9, 9, 9, 9, 9, 8, 8, 8, 8, 8, 7, 7, 7, 7, 7, 7, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 2 };
    constexpr float NOTHING = 1e-15F;
    constexpr float RISE = 1.0F / 16;
    constexpr float FALL = 1.0F / 8;
    constexpr size_t START = 12;
    constexpr size_t END = 5;
    constexpr size_t STEP = 4;
    constexpr int SUDDEN = 200;
    int most = 0;
    NAttack attack;
    for(size_t channel = 0; channel < channels; channel++)
    {
        const std::vector<float>& samples = sound[channel];
        std::vector<float> high(samples.size()); // without low tones
        float first = 0;
        float second = 0;
        for(size_t index = 0; index < samples.size(); index++)
        {
            const float sample = samples[index];
            const float old = first;
            high[index] = index < START ? 0 : first + sample;
            first = first - sample + second / 2;
            second = sample - old;
        }
        std::vector<float> energies(samples.size() / 2);
        float sum = 0;
        float state = 0;
        for(size_t index = 0; index < energies.size(); index++)
        {
            const float energy = high[2 * index] * high[2 * index] + high[2 * index + 1] * high[2 * index + 1];
            sum += energy;
            state = energy + (1 - RISE) * state;
            energies[index] = RISE * state;
        }
        state = 0;
        float highest = 0;
        for(float& energy : energies | std::views::reverse)
        {
            state = energy + (1 - FALL) * state;
            energy = FALL * state;
            highest = std::max(highest, energy);
        }
        const float count = static_cast<float>(energies.size());
        const float scale = count / (NOTHING + std::sqrt(sum * highest / 2 * count));
        int total = 0;
        for(size_t index = START; index + END < energies.size(); index += STEP)
        {
            constexpr float FINENESS = 64;
            const float value = FINENESS * scale * (energies[index] + NOTHING);
            total += INVERSE[static_cast<size_t>(std::clamp(value, 0.0F, static_cast<float>(INVERSE.size() - 1)))];
        }
        constexpr int SCALE = 64 * 4;
        constexpr int PARTS = 6;
        const int metric = SCALE * total / (PARTS * static_cast<int>(energies.size() - START - END));
        if(metric > most)
        {
            most = metric;
            attack.channel = channel;
        }
    }
    constexpr float WEIGHT = 27;
    constexpr float OFFSET = 42;
    constexpr float HIGHEST = 163;
    constexpr float SLOPE = 0.0069F;
    constexpr float BASE = 0.139F;
    const float size = std::max(0.0F, std::sqrt(WEIGHT * static_cast<float>(most)) - OFFSET);
    attack.isSudden = most > SUDDEN;
    attack.strength = std::sqrt(std::max(0.0F, SLOPE * std::min(HIGHEST, size) - BASE));
    return attack;
}

bool NCeltChoices::HasJump(const NValues& levels, const NValues& last, size_t channels)
{
    constexpr size_t FIRST = 2;
    NBandValues hidden{};
    for(size_t band = 0; band < BAND_COUNT; band++)
    {
        hidden[band] = channels == 2 ? std::max(last[0][band], last[1][band]) : last[0][band];
        hidden[band] = band == 0 ? hidden[band] : std::max(hidden[band], hidden[band - 1] - 1);
    }
    for(size_t band = BAND_COUNT - 1; band > 0; band--)
    {
        hidden[band - 1] = std::max(hidden[band - 1], hidden[band] - 1);
    }
    float sum = 0;
    for(size_t channel = 0; channel < channels; channel++)
    {
        for(size_t band = FIRST; band < BAND_COUNT - 1; band++)
        {
            sum += std::max(0.0F, std::max(0.0F, levels[channel][band]) - std::max(0.0F, hidden[band]));
        }
    }
    return sum > static_cast<float>(channels * (BAND_COUNT - 1 - FIRST));
}

NCeltChoices::NResolutions NCeltChoices::FindResolutions(std::span<const float> shapes, bool isTransient, float strength, const std::array<int, BAND_COUNT>& importance, int bytes)
{
    constexpr int LEVELS = static_cast<int>(SIZE_POWER);
    const float bias = 0.04F * std::max(-0.25F, 0.5F - strength);
    std::array<int, BAND_COUNT> wanted{}; // twice the best resolution
    for(size_t band = 0; band < BAND_COUNT; band++)
    {
        const std::span<const float> source = GetBand(shapes, band);
        std::vector<float> values(source.begin(), source.end());
        const bool isNarrow = NCeltBudget::GetWidth(band, 0) == 1;
        float least = GetSum(values, isTransient ? LEVELS : 0, bias);
        int best = 0;
        if(isTransient && !isNarrow)
        {
            std::vector<float> finer = values;
            NCeltBands::Cross(finer, BLOCK_COUNT);
            const float sum = GetSum(finer, LEVELS + 1, bias);
            best = sum < least ? -1 : 0;
            least = std::min(least, sum);
        }
        const int steps = LEVELS + (isTransient || isNarrow ? 0 : 1);
        for(int step = 0; step < steps; step++)
        {
            NCeltBands::Cross(values, size_t{ 1 } << step);
            const float sum = GetSum(values, isTransient ? LEVELS - step - 1 : step + 1, bias);
            best = sum < least ? step + 1 : best;
            least = std::min(least, sum);
        }
        wanted[band] = isTransient ? 2 * best : -2 * best;
        wanted[band] -= isNarrow && (wanted[band] == 0 || wanted[band] == -2 * LEVELS) ? 1 : 0;
    }

    // The cheapest way through all bands, where each change costs something
    constexpr int LEAST_COST = 80;
    constexpr int COST = 20480;
    const int change = std::max(LEAST_COST, COST / std::max(bytes, 1) + 2);
    NResolutions result;
    int least = std::numeric_limits<int>::max();
    for(const bool isOther : { false, true })
    {
        std::array<std::array<bool, 2>, BAND_COUNT> from{};
        std::array<int, 2> costs{ 0, isTransient ? 0 : change };
        for(size_t band = 0; band < BAND_COUNT; band++)
        {
            std::array<int, 2> next{};
            for(size_t state = 0; state < 2; state++)
            {
                const int stay = costs[state];
                const int move = costs[1 - state] + change;
                const bool isMoved = band > 0 && move < stay;
                from[band][state] = isMoved != (state == 1);
                const int distance = std::abs(wanted[band] - 2 * NCeltBands::GetResolution(SIZE_POWER, isTransient, isOther, state == 1));
                next[state] = (isMoved ? move : stay) + importance[band] * distance;
            }
            costs = next;
        }
        const int cost = std::min(costs[0], costs[1]);
        if(cost >= least || (isOther && !isTransient))
        {
            continue;
        }
        least = cost;
        result.isOther = isOther;
        bool state = costs[1] <= costs[0];
        for(size_t band = BAND_COUNT; band > 0; band--)
        {
            result.isChanged[band - 1] = state;
            state = from[band - 1][state ? 1 : 0];
        }
    }
    return result;
}

NCeltChoices::NBoosts NCeltChoices::FindBoosts(const NValues& levels, const NValues& longLevels, size_t channels, int bytes)
{
    constexpr int USUAL = 13; // the importance of a band that is not special
    constexpr int ENOUGH = 30 + 5 * static_cast<int>(SIZE_POWER);
    constexpr float HIGHEST = 4;
    NBoosts boosts;
    boosts.depth = std::numeric_limits<float>::lowest();
    NBandValues signal{};
    for(size_t band = 0; band < BAND_COUNT; band++)
    {
        signal[band] = (channels == 2 ? std::max(levels[0][band], levels[1][band]) : levels[0][band]) - GetNoise(band);
        boosts.depth = std::max(boosts.depth, signal[band]);
    }
    NBandValues hidden = signal;
    for(size_t band = 1; band < BAND_COUNT; band++)
    {
        hidden[band] = std::max(hidden[band], hidden[band - 1] - 2);
    }
    for(size_t band = BAND_COUNT - 1; band > 0; band--)
    {
        hidden[band - 1] = std::max(hidden[band - 1], hidden[band] - 3);
    }
    for(size_t band = 0; band < BAND_COUNT; band++)
    {
        constexpr float DEEP = 12;
        constexpr int FULL = 32;
        const float above = signal[band] - std::max({ 0.0F, boosts.depth - DEEP, hidden[band] });
        boosts.weights[band] = FULL >> std::clamp(-static_cast<int>(std::floor(0.5F + above)), 0, 5);
    }
    boosts.importance.fill(USUAL);
    if(bytes < ENOUGH)
    {
        return boosts;
    }

    NValues floors{};
    for(size_t channel = 0; channel < channels; channel++)
    {
        floors[channel] = GetFloor(longLevels[channel]);
    }
    for(size_t band = 0; band < BAND_COUNT; band++)
    {
        float above = std::max(0.0F, levels[0][band] - floors[0][band]);
        if(channels == 2)
        {
            constexpr float CROSS = 4; // One channel hides the noise of the other one.
            const float right = std::max(floors[1][band], floors[0][band] - CROSS);
            const float left = std::max(floors[0][band], right - CROSS);
            above = (std::max(0.0F, levels[0][band] - left) + std::max(0.0F, levels[1][band] - right)) / 2;
        }
        boosts.importance[band] = static_cast<int>(std::floor(0.5F + static_cast<float>(USUAL) * std::exp2(std::min(above, HIGHEST))));

        constexpr size_t LOW_END = 8;
        constexpr size_t HIGH_START = 12;
        constexpr int SMALL = 6;
        constexpr int LARGE = 48;
        above *= band < LOW_END ? 2.0F : band >= HIGH_START ? 0.5F
                                                            : 1.0F;
        above = std::min(above, HIGHEST);
        const int width = static_cast<int>(channels) * NCeltBudget::GetWidth(band, SIZE_POWER);
        int& steps = boosts.steps[band];
        if(width > LARGE)
        {
            steps = static_cast<int>(above * FINE);
            boosts.bits += steps * width;
        }
        else
        {
            steps = static_cast<int>(above * static_cast<float>(width) / SMALL);
            boosts.bits += steps * SMALL * FINE;
        }
    }
    return boosts;
}

NCeltBands::NSpread NCeltChoices::FindSpread(const NShapes& shapes, const std::array<int, BAND_COUNT>& weights, NCeltBands::NSpread last, int& average)
{
    using NSpread = NCeltBands::NSpread;
    int sum = 0;
    int count = 0;
    for(const std::span<const float> channel : shapes)
    {
        for(size_t band = 0; band < BAND_COUNT && !channel.empty(); band++)
        {
            constexpr size_t NARROW = 8;
            const std::span<const float> values = GetBand(channel, band);
            if(values.size() <= NARROW)
            {
                continue;
            }
            // How many values are much smaller than the others
            int kind = 0;
            for(const float limit : { 1.0F / 4, 1.0F / 16, 1.0F / 64 })
            {
                const ptrdiff_t small = std::ranges::count_if(values, [&values, limit](float value)
                                                              {
                                                                  return value * value * static_cast<float>(values.size()) < limit;
                                                              });
                kind += static_cast<size_t>(small) * 2 >= values.size() ? 1 : 0;
            }
            sum += kind * weights[band];
            count += weights[band];
        }
    }
    constexpr int SCALE = 256;
    constexpr std::array<int, 3> LIMITS{ 80, 256, 384 };
    average = (sum * SCALE / std::max(count, 1) + average) / 2;
    const int lastValue = (3 - static_cast<int>(last)) * (SCALE / 2) + SCALE / 4;
    const int value = (3 * average + lastValue + 2) / 4;
    return value < LIMITS[0] ? NSpread::STRONG : value < LIMITS[1] ? NSpread::NORMAL
                                             : value < LIMITS[2]   ? NSpread::LIGHT
                                                                   : NSpread::NONE;
}

bool NCeltChoices::IsDual(const NShapes& shapes)
{
    constexpr size_t USED_BANDS = 13;
    constexpr float HALF_ROOT = std::numbers::sqrt2_v<float> / 2;
    const size_t end = GetEdge(USED_BANDS);
    float plain = 0;
    float crossed = 0;
    for(size_t index = 0; index < end; index++)
    {
        const float left = shapes[0][index];
        const float right = shapes[1][index];
        plain += std::abs(left) + std::abs(right);
        crossed += std::abs(left + right) + std::abs(left - right);
    }
    const float count = static_cast<float>(2 * end);
    return (count + static_cast<float>(USED_BANDS)) * HALF_ROOT * crossed > count * plain;
}

size_t NCeltChoices::FindIntensity(int bitrate, size_t last)
{
    static constexpr std::array<int, BAND_COUNT> LIMITS{ 1, 2, 3, 4, 5, 6, 7, 8, 16, 24, 36, 44, 50, 56, 62, 67, 72, 79, 88, 106, 134 };
    static constexpr std::array<int, BAND_COUNT> MARGINS{ 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 3, 3, 4, 5, 6, 8, 8 };
    const int rate = bitrate / 1000;
    size_t band = 0;
    while(band < BAND_COUNT && rate >= LIMITS[band])
    {
        band++;
    }
    const bool isSimilar = (band > last && rate < LIMITS[last] + MARGINS[last]) || (band < last && rate > LIMITS[last - 1] - MARGINS[last - 1]);
    return isSimilar ? last : band;
}

int NCeltChoices::FindSlope(const NShapes& shapes, const NValues& levels, size_t intensity, float strength, int bitrate, float& saving)
{
    constexpr float USUAL = 5;
    constexpr int LOW_RATE = 64000;
    constexpr int HIGH_RATE = 80000;
    constexpr int MAX_SLOPE = 10;
    float slope = USUAL - std::clamp(static_cast<float>(HIGH_RATE - bitrate) / static_cast<float>(HIGH_RATE - LOW_RATE), 0.0F, 1.0F);
    const size_t channels = shapes[1].empty() ? 1 : 2;
    if(channels == 2)
    {
        constexpr size_t LOW_END = 8;
        constexpr float ONE = 1.001F;
        constexpr float WEIGHT = 0.75F;
        constexpr float MOST = 4;
        constexpr float STEP = 0.25F;
        const auto compare = [&shapes](size_t band)
        {
            const std::span<const float> left = GetBand(shapes[0], band);
            const std::span<const float> right = GetBand(shapes[1], band);
            return std::inner_product(left.begin(), left.end(), right.begin(), 0.0F);
        };
        float sum = 0;
        for(size_t band = 0; band < LOW_END; band++)
        {
            sum += compare(band) / static_cast<float>(LOW_END);
        }
        sum = std::min(1.0F, std::abs(sum));
        float least = sum;
        for(size_t band = LOW_END; band < intensity; band++)
        {
            least = std::min(least, std::abs(compare(band)));
        }
        const float same = std::log2(ONE - sum * sum);
        const float all = std::max(same / 2, std::log2(ONE - least * least));
        slope += std::max(-MOST, WEIGHT * same);
        saving = std::min(saving + STEP, -all / 2);
    }
    constexpr float MOST = 2;
    constexpr float PARTS = 6;
    float tilt = 0;
    for(size_t channel = 0; channel < channels; channel++)
    {
        for(size_t band = 0; band < BAND_COUNT - 1; band++)
        {
            tilt += levels[channel][band] * static_cast<float>(2 + 2 * static_cast<int>(band) - static_cast<int>(BAND_COUNT));
        }
    }
    tilt /= static_cast<float>(channels * (BAND_COUNT - 1));
    slope -= std::clamp((tilt + 1) / PARTS, -MOST, MOST);
    slope -= 2 * strength;
    return std::clamp(static_cast<int>(std::floor(0.5F + slope)), 0, MAX_SLOPE);
}

}
