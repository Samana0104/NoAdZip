#include "NMpegSplitter.h"

#include "NMpegTables.h"

namespace NoAdZip
{

namespace
{

constexpr size_t BANDS = NMpegHead::BAND_COUNT;
constexpr size_t SLOTS = NMpegHead::SLOTS_IN_GRANULE;
constexpr size_t STEP = 2 * BANDS;
constexpr size_t SHORT_SIZE = 6;
constexpr size_t SHORT_COUNT = 3;

using NLongRow = std::array<float, 2 * SLOTS>;
using NShortRow = std::array<float, 2 * SHORT_SIZE>;

[[nodiscard]] double GetWave(size_t index, size_t value, size_t size)
{
    // Divided by the half, the decoder gets the same size back.
    const double wave = std::cos(std::numbers::pi / static_cast<double>(4 * size) * static_cast<double>((2 * index + 1 + size) * (2 * value + 1))) * 2 / static_cast<double>(size);
    return wave;
}

// Undoes what RemoveAliases of the decoder does.
void AddAliases(NMpegHybridFilter::NGranule& values)
{
    static constexpr std::array<double, 8> FACTORS{ -0.6, -0.535, -0.33, -0.185, -0.095, -0.041, -0.0142, -0.0037 };
    static const std::array<std::pair<float, float>, 8> TURNS = []
    {
        std::array<std::pair<float, float>, 8> turns{};
        for(size_t index = 0; index < turns.size(); index++)
        {
            const double size = std::sqrt(1 + FACTORS[index] * FACTORS[index]);
            turns[index] = { static_cast<float>(1 / size), static_cast<float>(FACTORS[index] / size) };
        }
        return turns;
    }();
    for(size_t band = 1; band < BANDS; band++)
    {
        for(size_t index = 0; index < TURNS.size(); index++)
        {
            float& below = values[band * SLOTS - 1 - index];
            float& above = values[band * SLOTS + index];
            const float oldBelow = below;
            below = oldBelow * TURNS[index].first + above * TURNS[index].second;
            above = above * TURNS[index].first - oldBelow * TURNS[index].second;
        }
    }
}

}

NMpegSplitter::NMpegSplitter(std::span<const float> samples)
    : times((samples.size() - HISTORY) / BANDS)
{
    static const std::array<std::array<float, STEP>, BANDS> WAVES = []
    {
        std::array<std::array<float, STEP>, BANDS> waves{};
        for(size_t band = 0; band < BANDS; band++)
        {
            for(size_t index = 0; index < STEP; index++)
            {
                constexpr double SHIFT = 16;
                waves[band][index] = static_cast<float>(std::cos(std::numbers::pi / STEP * static_cast<double>(2 * band + 1) * (static_cast<double>(index) - SHIFT)));
            }
        }
        return waves;
    }();
    const std::array<float, 512>& window = NMpegTables::GetWindow();
    for(size_t slot = 0; slot < this->times.size(); slot++)
    {
        const float* const newest = samples.data() + slot * BANDS + window.size() - 1;
        std::array<float, STEP> sums{};
        for(size_t index = 0; index < window.size(); index++)
        {
            sums[index % STEP] += newest[-static_cast<ptrdiff_t>(index)] * window[index];
        }
        for(size_t band = 0; band < BANDS; band++)
        {
            constexpr float SCALE = 1.0F / BANDS;
            const float sum = std::inner_product(sums.begin(), sums.end(), WAVES[band].begin(), 0.0F);
            this->times[slot][band] = sum * SCALE;
        }
    }
}

NMpegSplitter::NGranule NMpegSplitter::GetSpectrum(size_t firstSlot, NBlockKind kind) const
{
    static const std::array<std::array<NLongRow, SLOTS>, 4> LONG_ROWS = []
    {
        std::array<std::array<NLongRow, SLOTS>, 4> rows{};
        for(size_t block = 0; block < rows.size(); block++)
        {
            const NLongRow& window = NMpegHybridFilter::GetWindow(static_cast<NBlockKind>(block));
            for(size_t value = 0; value < SLOTS; value++)
            {
                for(size_t index = 0; index < 2 * SLOTS; index++)
                {
                    rows[block][value][index] = static_cast<float>(GetWave(index, value, SLOTS)) * window[index];
                }
            }
        }
        return rows;
    }();
    static const std::array<NShortRow, SHORT_SIZE> SHORT_ROWS = []
    {
        std::array<NShortRow, SHORT_SIZE> rows{};
        for(size_t value = 0; value < SHORT_SIZE; value++)
        {
            for(size_t index = 0; index < 2 * SHORT_SIZE; index++)
            {
                rows[value][index] = static_cast<float>(GetWave(index, value, SHORT_SIZE) * std::sin(std::numbers::pi / (2 * SHORT_SIZE) * (static_cast<double>(index) + 0.5)));
            }
        }
        return rows;
    }();
    NGranule values{};
    for(size_t band = 0; band < BANDS; band++)
    {
        NLongRow samples{};
        for(size_t slot = 0; slot < samples.size(); slot++)
        {
            const float sample = this->times[firstSlot + slot][band];
            samples[slot] = (slot & band & 1) != 0 ? -sample : sample;
        }
        for(size_t value = 0; value < SLOTS; value++)
        {
            float& out = values[band * SLOTS + value];
            if(kind == NMpegHybridFilter::SHORT)
            {
                const auto start = samples.begin() + static_cast<ptrdiff_t>(SHORT_SIZE * (value % SHORT_COUNT + 1));
                const NShortRow& row = SHORT_ROWS[value / SHORT_COUNT];
                out = std::inner_product(row.begin(), row.end(), start, 0.0F);
            }
            else
            {
                const NLongRow& row = LONG_ROWS[kind][value];
                out = std::inner_product(row.begin(), row.end(), samples.begin(), 0.0F);
            }
        }
    }
    if(kind != NMpegHybridFilter::SHORT)
    {
        AddAliases(values);
    }
    return values;
}

}
