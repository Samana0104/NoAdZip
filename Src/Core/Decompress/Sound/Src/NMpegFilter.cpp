#include "NMpegFilter.h"

#include "NMpegTables.h"

namespace NoAdZip
{

namespace
{

constexpr size_t BANDS = NMpegHead::BAND_COUNT;
constexpr size_t SLOTS = NMpegHybridFilter::SLOTS;
constexpr size_t SHORT_SIZE = 6;
constexpr size_t SHORT_COUNT = 3;

using NLongRow = std::array<float, 2 * SLOTS>;
using NShortRow = std::array<float, 2 * SHORT_SIZE>;

// For each value, the wave that it stands for. They are cosines with the shape of the block.
[[nodiscard]] std::array<std::array<NLongRow, SLOTS>, 4> MakeLongRows()
{
    std::array<std::array<NLongRow, SLOTS>, 4> rows{};
    for(size_t kind = 0; kind < rows.size(); kind++)
    {
        const NLongRow& window = NMpegHybridFilter::GetWindow(static_cast<NMpegHybridFilter::NBlockKind>(kind));
        for(size_t value = 0; value < SLOTS; value++)
        {
            for(size_t index = 0; index < 2 * SLOTS; index++)
            {
                const double angle = std::numbers::pi / (4 * SLOTS) * static_cast<double>((2 * index + 1 + SLOTS) * (2 * value + 1));
                rows[kind][value][index] = static_cast<float>(std::cos(angle) * static_cast<double>(window[index]));
            }
        }
    }
    return rows;
}

[[nodiscard]] std::array<NShortRow, SHORT_SIZE> MakeShortRows()
{
    std::array<NShortRow, SHORT_SIZE> rows{};
    for(size_t value = 0; value < SHORT_SIZE; value++)
    {
        for(size_t index = 0; index < 2 * SHORT_SIZE; index++)
        {
            const double angle = std::numbers::pi / (4 * SHORT_SIZE) * static_cast<double>((2 * index + 1 + SHORT_SIZE) * (2 * value + 1));
            const double shape = std::sin(std::numbers::pi / (2 * SHORT_SIZE) * (static_cast<double>(index) + 0.5));
            rows[value][index] = static_cast<float>(std::cos(angle) * shape);
        }
    }
    return rows;
}

}

void NMpegBandFilter::Process(std::span<const float, NMpegHead::BAND_COUNT> bands, std::span<float, NMpegHead::BAND_COUNT> out)
{
    static const std::array<std::array<float, STEP>, BANDS> WAVES = []
    {
        std::array<std::array<float, STEP>, BANDS> waves{};
        for(size_t band = 0; band < BANDS; band++)
        {
            for(size_t index = 0; index < STEP; index++)
            {
                constexpr size_t SHIFT = 16;
                waves[band][index] = static_cast<float>(std::cos(std::numbers::pi / STEP * static_cast<double>((SHIFT + index) * (2 * band + 1))));
            }
        }
        return waves;
    }();
    this->start = (this->start + SIZE - STEP) % SIZE;
    const std::span<float, STEP> newest = std::span(this->past).subspan(this->start).first<STEP>();
    std::ranges::fill(newest, 0.0F);
    for(size_t band = 0; band < BANDS; band++)
    {
        const float value = bands[band];
        if(value != 0)
        {
            for(size_t index = 0; index < STEP; index++)
            {
                newest[index] += value * WAVES[band][index];
            }
        }
    }
    // Half of each older group is used: the first one of every second group, and the last one of the others.
    const std::array<float, 512>& window = NMpegTables::GetWindow();
    std::ranges::fill(out, 0.0F);
    for(size_t group = 0; group < window.size() / BANDS; group++)
    {
        const size_t place = (this->start + group * STEP + (group % 2 == 0 ? 0 : BANDS)) % SIZE;
        const float* const samples = this->past.data() + place;
        const float* const shape = window.data() + group * BANDS;
        for(size_t index = 0; index < BANDS; index++)
        {
            out[index] += samples[index] * shape[index];
        }
    }
}

const std::array<float, 2 * NMpegHybridFilter::SLOTS>& NMpegHybridFilter::GetWindow(NBlockKind kind)
{
    static const std::array<std::array<float, 2 * SLOTS>, 4> WINDOWS = []
    {
        std::array<std::array<float, 2 * SLOTS>, 4> windows{};
        const auto slope = [](size_t index, size_t size)
        {
            return static_cast<float>(std::sin(std::numbers::pi / static_cast<double>(2 * size) * (static_cast<double>(index) + 0.5)));
        };
        for(size_t index = 0; index < 2 * SLOTS; index++)
        {
            windows[LONG][index] = slope(index, SLOTS);
            // The start block falls as fast as a short one. The stop block is the same backwards.
            constexpr size_t FLAT_END = SLOTS + SHORT_SIZE;
            constexpr size_t FALL_END = FLAT_END + SHORT_SIZE;
            const float start = index < SLOTS ? slope(index, SLOTS) : index < FLAT_END ? 1
                                                                  : index < FALL_END   ? slope(index - FLAT_END + SHORT_SIZE, SHORT_SIZE)
                                                                                       : 0;
            windows[START][index] = start;
            windows[STOP][2 * SLOTS - 1 - index] = start;
        }
        return windows;
    }();
    return WINDOWS[kind];
}

void NMpegHybridFilter::Process(const NGranule& values, NBlockKind kind, size_t longBands, NGranule& out)
{
    static const std::array<std::array<NLongRow, SLOTS>, 4> LONG_ROWS = MakeLongRows();
    static const std::array<NShortRow, SHORT_SIZE> SHORT_ROWS = MakeShortRows();
    for(size_t band = 0; band < BANDS; band++)
    {
        const std::span<const float> input = std::span(values).subspan(band * SLOTS, SLOTS);
        NLongRow samples{};
        const bool isShort = kind == SHORT && band >= longBands;
        const std::array<NLongRow, SLOTS>& rows = LONG_ROWS[kind == SHORT || band < longBands ? LONG : kind];
        for(size_t value = 0; value < SLOTS; value++)
        {
            const float factor = input[value];
            if(factor == 0)
            {
                continue;
            }
            if(isShort)
            {
                const size_t window = value % SHORT_COUNT;
                float* const target = samples.data() + SHORT_SIZE * (window + 1);
                const NShortRow& row = SHORT_ROWS[value / SHORT_COUNT];
                for(size_t index = 0; index < row.size(); index++)
                {
                    target[index] += factor * row[index];
                }
            }
            else
            {
                const NLongRow& row = rows[value];
                for(size_t index = 0; index < row.size(); index++)
                {
                    samples[index] += factor * row[index];
                }
            }
        }
        // Every second sample of every second band is turned around, because the first split mirrors these bands.
        for(size_t slot = 0; slot < SLOTS; slot++)
        {
            const float sample = samples[slot] + this->rest[band][slot];
            out[slot * BANDS + band] = (slot & band & 1) != 0 ? -sample : sample;
            this->rest[band][slot] = samples[slot + SLOTS];
        }
    }
}

}
