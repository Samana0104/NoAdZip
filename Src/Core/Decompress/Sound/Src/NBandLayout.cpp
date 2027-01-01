#include "NBandLayout.h"

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

constexpr size_t BAND_COUNT = 64;

[[nodiscard]] size_t Round(double value)
{
    return static_cast<size_t>(std::max(std::floor(value + 0.5), 0.0));
}

// Divides the range into steps that grow by the same factor, and returns their widths in order.
[[nodiscard]] std::vector<size_t> DivideEvenly(size_t start, size_t end, size_t count)
{
    std::vector<size_t> widths;
    const double factor = static_cast<double>(end) / static_cast<double>(start);
    const auto getEdge = [start, factor, count](size_t index)
    {
        const double power = static_cast<double>(index) / static_cast<double>(count);
        return Round(static_cast<double>(start) * std::pow(factor, power));
    };
    for(size_t index = 0; index < count; index++)
    {
        widths.push_back(getEdge(index + 1) - getEdge(index));
    }
    std::ranges::sort(widths);
    return widths;
}

// Adds the edges behind the steps to the list.
void AddEdges(std::vector<size_t>& edges, const std::vector<size_t>& widths)
{
    for(const size_t width : widths)
    {
        if(width == 0)
        {
            ThrowDamaged();
        }
        edges.push_back(edges.back() + width);
    }
}

[[nodiscard]] size_t GetLowest(quint8 start, quint32 rate)
{
    struct NOffsets
    {
        quint32 rate = 0; // the highest one that they are for
        std::array<qint8, 16> values{};
    };
    static constexpr std::array<NOffsets, 6> OFFSETS{ { { 16000, { -8, -7, -6, -5, -4, -3, -2, -1, 0, 1, 2, 3, 4, 5, 6, 7 } },
                                                        { 22050, { -5, -4, -3, -2, -1, 0, 1, 2, 3, 4, 5, 6, 7, 9, 11, 13 } },
                                                        { 24000, { -5, -3, -2, -1, 0, 1, 2, 3, 4, 5, 6, 7, 9, 11, 13, 16 } },
                                                        { 32000, { -6, -4, -2, -1, 0, 1, 2, 3, 4, 5, 6, 7, 9, 11, 13, 16 } },
                                                        { 64000, { -4, -2, -1, 0, 1, 2, 3, 4, 5, 6, 7, 9, 11, 13, 16, 20 } },
                                                        { 96000, { -2, -1, 0, 1, 2, 3, 4, 5, 6, 7, 9, 11, 13, 16, 20, 24 } } } };
    constexpr quint32 MEDIUM_RATE = 32000;
    constexpr quint32 HIGH_RATE = 64000;
    const auto found = std::ranges::find_if(OFFSETS, [rate](const NOffsets& offsets)
                                            {
                                                return rate <= offsets.rate;
                                            });
    if(found == OFFSETS.end())
    {
        ThrowDamaged();
    }
    const double frequency = rate < MEDIUM_RATE ? 3000 : rate < HIGH_RATE ? 4000
                                                                          : 5000;
    const size_t middle = Round(frequency * 2 * BAND_COUNT / rate);
    return static_cast<size_t>(std::max(static_cast<int>(middle) + found->values[start], 1));
}

[[nodiscard]] size_t GetHighest(quint8 stop, size_t lowest, quint32 rate)
{
    constexpr quint8 TWICE = 14; // the lowest band
    constexpr quint8 THRICE = 15;
    constexpr size_t STEP_COUNT = 13;
    constexpr quint32 MEDIUM_RATE = 32000;
    constexpr quint32 HIGH_RATE = 64000;
    size_t highest = lowest * (stop == THRICE ? 3 : 2);
    if(stop < TWICE)
    {
        const double frequency = rate < MEDIUM_RATE ? 6000 : rate < HIGH_RATE ? 8000
                                                                              : 10000;
        const size_t start = Round(frequency * 2 * BAND_COUNT / rate);
        const std::vector<size_t> widths = DivideEvenly(start, BAND_COUNT, STEP_COUNT);
        highest = std::accumulate(widths.begin(), widths.begin() + stop, start);
    }
    return std::min(highest, BAND_COUNT);
}

}

void NBandLayout::NHead::Read(NBitSpan& bits)
{
    *this = {};
    this->isCoarse = bits.ReadFlag();
    this->edges.start = static_cast<quint8>(bits.Read(4));
    this->edges.stop = static_cast<quint8>(bits.Read(4));
    this->edges.skipped = static_cast<quint8>(bits.Read(3));
    bits.Skip(2);
    const bool hasEdges = bits.ReadFlag();
    const bool hasLimits = bits.ReadFlag();
    if(hasEdges)
    {
        this->edges.scale = static_cast<quint8>(bits.Read(2));
        this->edges.isWarped = bits.ReadFlag();
        this->edges.noiseBands = static_cast<quint8>(bits.Read(2));
    }
    if(hasLimits)
    {
        this->limitBands = static_cast<quint8>(bits.Read(2));
        this->limit = static_cast<quint8>(bits.Read(2));
        this->isBandWise = !bits.ReadFlag();
        this->isSmooth = !bits.ReadFlag();
    }
}

NBandLayout::NBandLayout(const NHead& head, quint32 rate)
{
    constexpr size_t MAX_START = 32;
    SetMain(head.edges, rate);
    if(head.edges.skipped >= this->main.size() - 1)
    {
        ThrowDamaged();
    }
    this->fine.assign(this->main.begin() + head.edges.skipped, this->main.end());
    this->start = this->fine.front();
    this->count = this->fine.back() - this->start;
    if(this->start > MAX_START || this->count > MAX_COUNT || this->fine.back() > BAND_COUNT)
    {
        ThrowDamaged();
    }

    // The rough parts are pairs of the fine ones. If one is left, it comes first.
    const size_t fineCount = this->fine.size() - 1;
    this->rough.push_back(this->start);
    for(size_t index = fineCount % 2 == 0 ? 2 : 1; index <= fineCount; index += 2)
    {
        this->rough.push_back(this->fine[index]);
    }

    const size_t roughCount = this->rough.size() - 1;
    const double octaves = std::log2(static_cast<double>(this->highest) / static_cast<double>(this->start));
    const size_t noiseCount = std::max<size_t>(Round(head.edges.noiseBands * octaves), 1);
    if(noiseCount > MAX_NOISE_PARTS)
    {
        ThrowDamaged();
    }
    size_t place = 0;
    this->noise.push_back(this->start);
    for(size_t index = 0; index < noiseCount; index++)
    {
        place += (roughCount - place) / (noiseCount - index);
        this->noise.push_back(this->rough[place]);
    }
    SetPatches(rate);
    SetLimits(head.limitBands);
}

const std::vector<size_t>& NBandLayout::GetParts(bool isFine) const
{
    return isFine ? this->fine : this->rough;
}

void NBandLayout::SetMain(const NHead::NEdges& edges, quint32 rate)
{
    constexpr quint32 LOW_RATE = 32000;
    constexpr quint32 MEDIUM_RATE = 44100;
    this->lowest = GetLowest(edges.start, rate);
    this->highest = GetHighest(edges.stop, this->lowest, rate);
    const size_t maxCount = rate <= LOW_RATE ? MAX_COUNT : rate <= MEDIUM_RATE ? 35
                                                                               : 32;
    if(this->highest <= this->lowest || this->highest - this->lowest > maxCount)
    {
        ThrowDamaged();
    }
    const size_t size = this->highest - this->lowest;
    this->main = { this->lowest };
    if(edges.scale == 0)
    {
        // Steps of the same width. Some of them are changed so that they end at the right place.
        const size_t width = edges.isWarped ? 2 : 1;
        const size_t pairs = edges.isWarped ? (size + 2) / 4 : size / 2;
        std::vector<size_t> widths(pairs * 2, width);
        size_t sum = widths.size() * width;
        for(size_t index = 0; sum > size && index < widths.size(); index++, sum--)
        {
            widths[index]--;
        }
        for(size_t index = widths.size(); sum < size && index > 0; index--, sum++)
        {
            widths[index - 1]++;
        }
        AddEdges(this->main, widths);
    }
    else
    {
        constexpr std::array<size_t, 4> STEPS{ 0, 12, 10, 8 }; // in an octave
        constexpr double MAX_RATIO = 2.2449;                   // for only one range
        constexpr double WARP = 1.3;
        const auto getCount = [&edges, STEPS](size_t from, size_t to, double warp)
        {
            return 2 * Round(static_cast<double>(STEPS[edges.scale]) * std::log2(static_cast<double>(to) / static_cast<double>(from)) / (2 * warp));
        };
        const bool hasTwo = static_cast<double>(this->highest) / static_cast<double>(this->lowest) > MAX_RATIO;
        const size_t middle = hasTwo ? this->lowest * 2 : this->highest;
        const std::vector<size_t> first = DivideEvenly(this->lowest, middle, getCount(this->lowest, middle, 1));
        AddEdges(this->main, first);
        if(hasTwo)
        {
            std::vector<size_t> second = DivideEvenly(middle, this->highest, getCount(middle, this->highest, edges.isWarped ? WARP : 1));
            if(!first.empty() && !second.empty() && second.front() < first.back())
            {
                const size_t change = std::min(first.back() - second.front(), (second.back() - second.front()) / 2);
                second.front() += change;
                second.back() -= change;
                std::ranges::sort(second);
            }
            AddEdges(this->main, second);
        }
    }
    if(this->main.size() < 2)
    {
        ThrowDamaged();
    }
}

void NBandLayout::SetPatches(quint32 rate)
{
    constexpr double GOAL = 2.048e6; // the patches should meet at 16 kHz
    constexpr size_t MIN_COUNT = 3;
    const size_t end = this->start + this->count;
    const size_t goal = Round(GOAL / rate);
    size_t last = this->main.size() - 1;
    if(goal < end)
    {
        last = static_cast<size_t>(std::ranges::lower_bound(this->main, goal) - this->main.begin());
    }
    size_t source = this->lowest;
    size_t target = this->start;
    for(size_t edge = 0; edge != end;)
    {
        // Tones can only move by an even number of bands.
        size_t place = last + 1;
        size_t odd = 0;
        do
        {
            if(place == 0)
            {
                ThrowDamaged();
            }
            place--;
            edge = this->main[place];
            odd = (edge + this->lowest) % 2;
        } while(edge + odd + 1 > this->lowest + source);
        const size_t size = edge - std::min(edge, target);
        if(size > 0)
        {
            if(this->patches.size() == MAX_PATCHES || size + odd > this->lowest)
            {
                ThrowDamaged();
            }
            this->patches.push_back({ this->lowest - odd - size, size });
            source = edge;
            target = edge;
        }
        else if(source == this->start)
        {
            ThrowDamaged(); // no way to go on
        }
        else
        {
            source = this->start;
        }
        if(this->main[last] < edge + MIN_COUNT)
        {
            last = this->main.size() - 1;
        }
    }
    if(this->patches.size() > 1 && this->patches.back().count < MIN_COUNT)
    {
        this->patches.pop_back();
    }
}

void NBandLayout::SetLimits(quint8 limitBands)
{
    this->limits = { this->start, this->start + this->count };
    if(limitBands > 0)
    {
        constexpr std::array<double, 4> STEPS{ 0, 1.2, 2, 3 }; // in an octave
        constexpr double MIN_SIZE = 0.49;
        std::vector<size_t> borders{ this->start };
        for(const NPatch& patch : this->patches)
        {
            borders.push_back(borders.back() + patch.count);
        }
        this->limits = this->rough;
        this->limits.insert(this->limits.end(), borders.begin() + 1, borders.end() - 1);
        std::ranges::sort(this->limits);
        const auto isBorder = [&borders](size_t edge)
        {
            return std::ranges::find(borders, edge) != borders.end();
        };
        for(size_t index = 1; index < this->limits.size();)
        {
            const size_t edge = this->limits[index];
            const size_t before = this->limits[index - 1];
            const double size = std::log2(static_cast<double>(edge) / static_cast<double>(before)) * STEPS[limitBands];
            if(size >= MIN_SIZE)
            {
                index++;
            }
            else if(edge == before || !isBorder(edge))
            {
                this->limits.erase(this->limits.begin() + static_cast<qptrdiff>(index));
            }
            else if(!isBorder(before))
            {
                this->limits.erase(this->limits.begin() + static_cast<qptrdiff>(index) - 1);
            }
            else
            {
                index++;
            }
        }
    }
    for(size_t& edge : this->limits)
    {
        edge -= this->start;
    }
}

}
