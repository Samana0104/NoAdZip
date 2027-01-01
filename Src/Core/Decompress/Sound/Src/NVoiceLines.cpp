#include "NVoiceLines.h"

#include "NVoiceMath.h"

namespace NoAdZip
{

namespace
{

using NMath = NVoiceMath;
using NFilter = NVoiceLines::NFilter;

constexpr qint32 END = 1 << 15;    // the place of the highest tone
constexpr unsigned FINE_BITS = 17; // of the filter until it is rounded
constexpr unsigned FILTER_BITS = 12;
constexpr unsigned CUT_BITS = FINE_BITS - FILTER_BITS;
constexpr qint32 ONE = 1 << 16;

using NFine = std::array<qint32, NVoiceLines::MAX_ORDER>;
using NHalf = std::array<qint32, NVoiceLines::MAX_ORDER / 2 + 1>;

// Multiplies the parts for every second line.
[[nodiscard]] NHalf Join(const NFine& places, size_t first, size_t count)
{
    constexpr unsigned BITS = 16;
    NHalf result{};
    result[0] = 1 << BITS;
    result[1] = -places[first];
    for(size_t index = 1; index < count; index++)
    {
        const qint64 place = places[first + 2 * index];
        result[index + 1] = static_cast<qint32>(2 * qint64{ result[index - 1] } - NMath::Round(place * result[index], BITS));
        for(size_t other = index; other > 1; other--)
        {
            result[other] = static_cast<qint32>(qint64{ result[other] } + result[other - 2] - NMath::Round(place * result[other - 1], BITS));
        }
        result[1] = static_cast<qint32>(result[1] - place);
    }
    return result;
}

// Makes old samples count less. scale: below 65536, which is 1
void Weaken(std::span<qint32> filter, qint32 scale)
{
    constexpr unsigned BITS = 16;
    const qint32 step = scale - ONE;
    for(qint32& value : filter)
    {
        value = NMath::Multiply(value, scale);
        scale += static_cast<qint32>(NMath::Round(qint64{ scale } * step, BITS));
    }
}

[[nodiscard]] NFilter RoundFilter(std::span<const qint32> fine)
{
    NFilter filter{};
    std::ranges::transform(fine, filter.begin(), [](qint32 value)
                           {
                               return NMath::LimitSample(NMath::Round(value, CUT_BITS));
                           });
    return filter;
}

// Rounds a filter after all its values are small enough.
[[nodiscard]] NFilter FitFilter(std::span<qint32> fine)
{
    constexpr int MAX_TRIES = 10;
    constexpr qint32 HIGHEST = std::numeric_limits<qint16>::max();
    constexpr qint32 LIMIT = 163838;
    constexpr qint32 WEAKER = 65470; // 0.999
    constexpr unsigned BITS = 14;
    for(int attempt = 0; attempt < MAX_TRIES; attempt++)
    {
        const auto largest = std::ranges::max_element(fine, {}, [](qint32 value)
                                                      {
                                                          return std::abs(qint64{ value });
                                                      });
        const qint64 size = std::min<qint64>(NMath::Round(std::abs(qint64{ *largest }), CUT_BITS), LIMIT);
        if(size <= HIGHEST)
        {
            return RoundFilter(fine);
        }
        const qint64 place = largest - fine.begin() + 1;
        Weaken(fine, WEAKER - static_cast<qint32>(((size - HIGHEST) << BITS) / (size * place >> 2)));
    }
    const NFilter filter = RoundFilter(fine);
    std::transform(filter.begin(), filter.begin() + static_cast<ptrdiff_t>(fine.size()), fine.begin(), [](qint16 value)
                   {
                       return qint32{ value } << CUT_BITS;
                   });
    return filter;
}

// Whether sound fades away in the filter, and does not get louder and louder
[[nodiscard]] bool IsStable(const NFilter& filter, size_t order)
{
    constexpr unsigned BITS = 24;
    constexpr qint32 HIGHEST = 16773022;  // 0.99975
    constexpr qint32 LEAST_GAIN = 107374; // 1 / 10000
    constexpr unsigned WORD = 32;
    constexpr unsigned PART_BITS = 31;
    constexpr qint32 FULL = 1 << 30;
    const qint32 sum = std::accumulate(filter.begin(), filter.begin() + static_cast<ptrdiff_t>(order), qint32{ 0 });
    if(sum >= 1 << FILTER_BITS)
    {
        return false;
    }
    NFine values{};
    std::ranges::transform(filter, values.begin(), [](qint16 value)
                           {
                               return qint32{ value } * (1 << (BITS - FILTER_BITS));
                           });
    qint32 gain = FULL;
    for(size_t index = order; index > 0; index--)
    {
        const size_t last = index - 1;
        if(values[last] > HIGHEST || values[last] < -HIGHEST)
        {
            return false;
        }
        const qint64 part = -(qint64{ values[last] } * (1 << (PART_BITS - BITS)));
        const qint32 left = FULL - static_cast<qint32>(part * part >> WORD);
        gain = static_cast<qint32>((qint64{ gain } * left >> WORD) * 4);
        if(gain < LEAST_GAIN)
        {
            return false;
        }
        const int shift = static_cast<int>(WORD) - std::countl_zero(static_cast<quint32>(left));
        const qint64 inverse = last == 0 ? 0 : NMath::Invert(left, shift + 30);
        for(size_t other = 0; other < (last + 1) / 2; other++)
        {
            qint32& first = values[other];
            qint32& second = values[last - other - 1];
            const qint64 newFirst = NMath::Round(NMath::Limit(first - NMath::Round(second * part, PART_BITS)) * inverse, static_cast<unsigned>(shift));
            const qint64 newSecond = NMath::Round(NMath::Limit(second - NMath::Round(first * part, PART_BITS)) * inverse, static_cast<unsigned>(shift));
            if(newFirst != NMath::Limit(newFirst) || newSecond != NMath::Limit(newSecond))
            {
                return false;
            }
            first = static_cast<qint32>(newFirst);
            second = static_cast<qint32>(newSecond);
        }
    }
    return true;
}

}

NVoiceLines::NPart NVoiceLines::GetPart(const NVoiceTables::NLines& tables, size_t book, size_t index)
{
    constexpr size_t STEP_COUNT = 9;
    constexpr unsigned STEP_MASK = 7;
    const unsigned entry = tables.parts[(book * tables.order + index) / 2] >> (index % 2 * 4);
    NPart part;
    part.steps = tables.steps.subspan((entry >> 1 & STEP_MASK) * STEP_COUNT, STEP_COUNT);
    part.link = tables.links[index + (entry & 1) * (tables.order - 1)];
    return part;
}

NVoiceLines::NLines NVoiceLines::Read(const NVoiceTables::NLines& tables, size_t book, std::span<const int> steps)
{
    constexpr qint32 STEP = 1 << 10;
    constexpr qint32 NARROWER = 102; // 0.1. Steps are a bit closer to 0.
    NLines lines{};
    qint32 last = 0;
    for(size_t next = tables.order; next > 0; next--)
    {
        const size_t index = next - 1;
        const qint32 linked = last * GetPart(tables, book, index).link >> 8;
        const qint32 step = steps[index] * STEP - (steps[index] > 0 ? NARROWER : steps[index] < 0 ? -NARROWER
                                                                                                  : 0);
        last = linked + NVoiceMath::Multiply(step, tables.step);
        const size_t place = book * tables.order + index;
        const qint32 line = last * (1 << 14) / tables.weights[place] + (qint32{ tables.lines[place] } << 7);
        lines[index] = std::clamp(line, 0, END - 1);
    }
    Spread(tables, lines);
    return lines;
}

// Moves lines that are too close to each other.
void NVoiceLines::Spread(const NVoiceTables::NLines& tables, NLines& lines)
{
    constexpr int MAX_TRIES = 20;
    const std::span<const qint16> distances = tables.distances;
    const size_t order = tables.order;
    for(int attempt = 0; attempt < MAX_TRIES; attempt++)
    {
        size_t worst = 0;
        qint32 least = lines[0] - distances[0];
        for(size_t index = 1; index <= order; index++)
        {
            const qint32 free = (index == order ? END : lines[index]) - lines[index - 1] - distances[index];
            if(free < least)
            {
                least = free;
                worst = index;
            }
        }
        if(least >= 0)
        {
            return;
        }
        if(worst == 0)
        {
            lines[0] = distances[0];
        }
        else if(worst == order)
        {
            lines[order - 1] = END - distances[order];
        }
        else
        {
            const qint32 half = distances[worst] >> 1;
            const qint32 lowest = std::accumulate(distances.begin(), distances.begin() + static_cast<ptrdiff_t>(worst), half);
            const qint32 highest = END - std::accumulate(distances.begin() + static_cast<ptrdiff_t>(worst) + 1, distances.end(), half);
            const qint32 middle = std::clamp(static_cast<qint32>(NVoiceMath::Round(lines[worst - 1] + lines[worst], 1)), lowest, highest);
            lines[worst - 1] = middle - half;
            lines[worst] = lines[worst - 1] + distances[worst];
        }
    }

    std::sort(lines.begin(), lines.begin() + static_cast<ptrdiff_t>(order));
    lines[0] = std::max<qint32>(lines[0], distances[0]);
    for(size_t index = 1; index < order; index++)
    {
        lines[index] = std::max(lines[index], std::min(lines[index - 1] + distances[index], END - 1));
    }
    lines[order - 1] = std::min(lines[order - 1], END - distances[order]);
    for(size_t index = order - 1; index > 0; index--)
    {
        lines[index - 1] = std::min(lines[index - 1], lines[index] - distances[index]);
    }
}

NVoiceLines::NFilter NVoiceLines::MakeFilter(const NLines& lines, size_t order)
{
    // The lines are not used in turn, because this loses less when numbers are rounded.
    static constexpr std::array<quint8, 10> SHORT_ORDER{ 0, 9, 6, 3, 4, 5, 8, 1, 2, 7 };
    static constexpr std::array<quint8, 16> LONG_ORDER{ 0, 15, 8, 7, 4, 11, 12, 3, 2, 13, 10, 5, 6, 9, 14, 1 };
    constexpr unsigned STEP_BITS = 8; // between two values in the table
    constexpr int MAX_TRIES = 16;
    NFine places{};
    for(size_t index = 0; index < order; index++)
    {
        const size_t step = static_cast<size_t>(lines[index]) >> STEP_BITS;
        const qint32 part = lines[index] & ((1 << STEP_BITS) - 1);
        const qint32 start = NVoiceTables::COSINES[step];
        const qint32 value = start * (1 << STEP_BITS) + (NVoiceTables::COSINES[step + 1] - start) * part;
        places[order == MAX_ORDER ? LONG_ORDER[index] : SHORT_ORDER[index]] = static_cast<qint32>(NVoiceMath::Round(value, 4));
    }
    const size_t half = order / 2;
    const NHalf first = Join(places, 0, half);
    const NHalf second = Join(places, 1, half);
    NFine fine{};
    for(size_t index = 0; index < half; index++)
    {
        const qint64 sum = qint64{ first[index + 1] } + first[index];
        const qint64 difference = qint64{ second[index + 1] } - second[index];
        fine[index] = static_cast<qint32>(-difference - sum);
        fine[order - index - 1] = static_cast<qint32>(difference - sum);
    }
    const std::span<qint32> used = std::span(fine).first(order);
    NFilter filter = FitFilter(used);
    for(int attempt = 0; attempt < MAX_TRIES && !IsStable(filter, order); attempt++)
    {
        Weaken(used, ONE - (2 << attempt));
        filter = RoundFilter(used);
    }
    return filter;
}

}
