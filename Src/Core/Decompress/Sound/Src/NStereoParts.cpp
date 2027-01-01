#include "NStereoParts.h"

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

constexpr size_t BAND_COUNT = NBandFilter::BAND_COUNT;
constexpr size_t MIDDLE = 6; // of a filter
constexpr size_t FILTER_SIZE = MIDDLE * 2 + 1;
constexpr float PI = std::numbers::pi_v<float>;

using NComplex = NStereoParts::NComplex;
using NHalfFilter = std::array<float, MIDDLE + 1>; // the other half is its mirror image

// How one of the lowest bands is split
struct NLowSplit
{
    NHalfFilter filter{};
    size_t count = 0;
    bool isReal = false; // the two halves of a band
};

constexpr std::array<NLowSplit, 3> ROUGH_SPLITS{ { { { 0.00746082949812F, 0.02270420949825F, 0.04546865930473F, 0.07266113929591F, 0.09885108575264F, 0.11793710567217F, 0.125F }, 8, false },
                                                   { { 0, 0.01899487526049F, 0, -0.07293139167538F, 0, 0.30596630545168F, 0.5F }, 2, true },
                                                   { { 0, 0.01899487526049F, 0, -0.07293139167538F, 0, 0.30596630545168F, 0.5F }, 2, true } } };
constexpr NHalfFilter QUARTER_FILTER{ -0.05908211155639F, -0.04871498374946F, 0, 0.07778723915851F, 0.16486303567403F, 0.23279856662996F, 0.25F };
constexpr std::array<NLowSplit, 5> FINE_SPLITS{ { { { 0.04081179924692F, 0.03812810994926F, 0.05144908135699F, 0.06399831151592F, 0.07428313801106F, 0.08100347892914F, 0.08333333333333F }, 12, false },
                                                  { { 0.01565675600122F, 0.03752716391991F, 0.05417891378782F, 0.08417044116767F, 0.10307344158036F, 0.12222452249753F, 0.125F }, 8, false },
                                                  { QUARTER_FILTER, 4, false },
                                                  { QUARTER_FILTER, 4, false },
                                                  { QUARTER_FILTER, 4, false } } };

// Spreads numbers for 10 parts over 20.
void DoubleParts(std::span<int> numbers, size_t count)
{
    for(size_t part = count; part-- > 0;)
    {
        numbers[part * 2 + 1] = numbers[part];
        numbers[part * 2] = numbers[part];
    }
}

// The parts of 20 that each of 34 is made of
constexpr std::array<std::array<quint8, 2>, 34> FINE_SOURCES{ { { 0, 0 }, { 0, 1 }, { 1, 1 }, { 2, 2 }, { 2, 3 }, { 3, 3 }, { 4, 4 }, { 4, 4 }, { 5, 5 }, { 5, 5 }, { 6, 6 }, { 7, 7 }, { 8, 8 }, { 8, 8 }, { 9, 9 }, { 9, 9 }, { 10, 10 }, { 11, 11 }, { 12, 12 }, { 13, 13 }, { 14, 14 }, { 14, 14 }, { 15, 15 }, { 15, 15 }, { 16, 16 }, { 16, 16 }, { 17, 17 }, { 17, 17 }, { 18, 18 }, { 18, 18 }, { 18, 18 }, { 18, 18 }, { 19, 19 }, { 19, 19 } } };

constexpr size_t ROUGH_PARTS = 20;
constexpr size_t ROUGH_TURNED = 11; // parts with a turn

void MakeFine(std::span<int> numbers)
{
    const std::vector<int> rough(numbers.begin(), numbers.begin() + ROUGH_PARTS);
    for(size_t part = 0; part < numbers.size(); part++)
    {
        numbers[part] = (rough[FINE_SOURCES[part][0]] + rough[FINE_SOURCES[part][1]]) / 2;
    }
}

[[nodiscard]] NComplex GetUnit(float angle)
{
    return std::polar(1.0F, angle);
}

}

// One of the bands after the lowest ones are split
struct NStereoParts::NBandKind
{
    size_t source = 0;                          // the band that it is from
    size_t part = 0;                            // with its numbers
    bool isBelow = false;                       // the frequencies are below 0, so it turns the other way
    std::array<NComplex, FILTER_SIZE> filter{}; // only for the lowest bands
    size_t delay = 0;                           // of the other sound
    bool hasLinks = false;
    NComplex turn;
    std::array<NComplex, LINK_COUNT> linkTurns{};
    std::array<float, LINK_COUNT> weights{};
};

// All bands for 20 or 34 parts
struct NStereoParts::NSplit
{
    explicit NSplit(bool isFine)
        : partCount(isFine ? MAX_PARTS : ROUGH_PARTS)
        , turnedCount(isFine ? MAX_TURNED : ROUGH_TURNED)
        , lowCount(isFine ? FINE_SPLITS.size() : ROUGH_SPLITS.size())
    {
        constexpr std::array<quint8, 10> ROUGH_LOW_PARTS{ 1, 0, 0, 1, 2, 3, 5, 4, 6, 7 };
        constexpr std::array<quint8, 32> FINE_LOW_PARTS{ 0, 1, 2, 3, 4, 5, 6, 6, 7, 2, 1, 0, 10, 10, 4, 5, 6, 7, 8, 9, 10, 11, 12, 9, 14, 11, 12, 13, 14, 15, 16, 13 };
        constexpr std::array<quint8, 12> ROUGH_ENDS{ 4, 5, 6, 7, 8, 9, 11, 14, 18, 23, 35, 64 }; // of the parts above
        constexpr std::array<quint8, 18> FINE_ENDS{ 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 21, 24, 27, 30, 33, 37, 41, 64 };
        constexpr size_t ROUGH_FIRST = 8; // part of the bands that are not split
        constexpr size_t FINE_FIRST = 16;
        const std::span<const quint8> lowParts = isFine ? std::span<const quint8>(FINE_LOW_PARTS) : std::span<const quint8>(ROUGH_LOW_PARTS);
        const std::span<const quint8> ends = isFine ? std::span<const quint8>(FINE_ENDS) : std::span<const quint8>(ROUGH_ENDS);
        for(size_t band = 0; band < this->lowCount; band++)
        {
            AddLow(isFine ? FINE_SPLITS[band] : ROUGH_SPLITS[band], band, lowParts);
        }
        size_t part = 0;
        for(size_t band = this->lowCount; band < BAND_COUNT; band++)
        {
            part += band >= ends[part] ? 1 : 0;
            NBandKind kind;
            kind.source = band;
            kind.part = part + (isFine ? FINE_FIRST : ROUGH_FIRST);
            this->bands.push_back(kind);
        }
        SetFilters(isFine);
    }

    size_t partCount;
    size_t turnedCount;
    size_t lowCount; // bands that are split
    std::vector<NBandKind> bands;

private:
    // Adds a filter for each part of a band.
    void AddLow(const NLowSplit& split, size_t source, std::span<const quint8> parts)
    {
        // Two pairs of the eight rough parts are added up. The ones below the band come first there.
        constexpr std::array<std::array<quint8, 2>, 6> ROUGH_PAIRS{ { { 6, 6 }, { 7, 7 }, { 0, 0 }, { 1, 1 }, { 2, 5 }, { 3, 4 } } };
        constexpr size_t FINE_BELOW = 9;
        const bool isPaired = source == 0 && this->lowCount == ROUGH_SPLITS.size();
        for(size_t index = 0; index < (isPaired ? ROUGH_PAIRS.size() : split.count); index++)
        {
            NBandKind kind;
            kind.source = source;
            kind.part = parts[this->bands.size()];
            kind.isBelow = isPaired ? index < 2 : source == 0 && index >= FINE_BELOW;
            const std::array<size_t, 2> places = isPaired ? std::array<size_t, 2>{ ROUGH_PAIRS[index][0], ROUGH_PAIRS[index][1] } : std::array{ index, index };
            AddFilter(kind, split, places[0]);
            if(places[0] != places[1])
            {
                AddFilter(kind, split, places[1]);
            }
            this->bands.push_back(kind);
        }
    }

    static void AddFilter(NBandKind& kind, const NLowSplit& split, size_t place)
    {
        const float turn = static_cast<float>(place) + (split.isReal ? 0 : 0.5F);
        for(size_t tap = 0; tap < FILTER_SIZE; tap++)
        {
            const float weight = split.filter[std::min(tap, FILTER_SIZE - 1 - tap)];
            const float angle = 2 * PI / static_cast<float>(split.count) * turn * (MIDDLE - static_cast<float>(tap));
            kind.filter[tap] += split.isReal ? NComplex(weight * std::cos(angle)) : weight * GetUnit(angle);
        }
    }

    void SetFilters(bool isFine)
    {
        // The middles of the bands, as they are in the standard
        constexpr std::array<float, 10> ROUGH_MIDDLES{ -0.375F, -0.125F, 0.125F, 0.375F, 0.625F, 0.875F, 1.75F, 1.25F, 2.25F, 2.75F };
        constexpr std::array<float, 32> FINE_MIDDLES{ 2, 6, 10, 14, 18, 22, 26, 30, 34, -10, -6, -2, 51, 57, 15, 21, 27, 33, 39, 45, 54, 66, 78, 42, 102, 66, 78, 90, 102, 114, 126, 90 };
        constexpr float FINE_SCALE = 24;
        constexpr std::array<float, LINK_COUNT> LINK_TURNS{ 0.43F, 0.75F, 0.347F };
        constexpr std::array<float, LINK_COUNT> WEIGHTS{ 0.65143905753106F, 0.56471812200776F, 0.48954165955695F };
        constexpr float TURN = 0.39F;
        constexpr float FALL = 0.05F;
        constexpr size_t LINKED_END = 23; // bands below it have all filters
        constexpr size_t DELAYED_END = 35;
        constexpr size_t LINKED_DELAY = 2;
        const size_t fallStart = isFine ? 32 : 10;
        for(size_t index = 0; index < this->bands.size(); index++)
        {
            NBandKind& kind = this->bands[index];
            const bool isLow = kind.source < this->lowCount;
            const float middle = !isLow ? static_cast<float>(kind.source) + 0.5F : isFine ? FINE_MIDDLES[index] / FINE_SCALE
                                                                                          : ROUGH_MIDDLES[index];
            kind.hasLinks = kind.source < LINKED_END;
            kind.delay = kind.hasLinks ? LINKED_DELAY : kind.source < DELAYED_END ? MAX_DELAY
                                                                                  : 1;
            kind.turn = GetUnit(-PI * TURN * middle);
            const float weight = 1 - FALL * static_cast<float>(index - std::min(index, fallStart));
            for(size_t link = 0; link < LINK_COUNT; link++)
            {
                kind.linkTurns[link] = GetUnit(-PI * LINK_TURNS[link] * middle);
                kind.weights[link] = WEIGHTS[link] * std::clamp(weight, 0.0F, 1.0F);
            }
        }
    }
};

NStereoParts::NStereoParts()
    : sound(MAX_BANDS)
    , other(MAX_BANDS)
    , delayed(MAX_BANDS)
    , links(MAX_BANDS)
{
}

const NStereoParts::NSplit& NStereoParts::GetSplit(bool isFine)
{
    static const NSplit ROUGH(false);
    static const NSplit FINE(true);
    return isFine ? FINE : ROUGH;
}

void NStereoParts::Read(NBitSpan& bits, size_t end)
{
    constexpr quint8 MODE_COUNT = 6;
    constexpr quint8 SIZE_COUNT = 3;
    constexpr std::array<size_t, SIZE_COUNT> PART_COUNTS{ 10, ROUGH_PARTS, MAX_PARTS };
    constexpr std::array<size_t, SIZE_COUNT> TURNED_COUNTS{ 5, ROUGH_TURNED, MAX_TURNED };
    constexpr int MAX_LIKENESS = 7;
    constexpr int MAX_TURN = 7;
    constexpr int MAX_PLACE = 7;
    constexpr int MAX_FINE_PLACE = 15;
    const auto readMode = [&bits]
    {
        const auto mode = static_cast<quint8>(bits.Read(3));
        if(mode >= MODE_COUNT)
        {
            ThrowDamaged();
        }
        return mode;
    };
    if(bits.ReadFlag())
    {
        this->hasPlaces = bits.ReadFlag();
        this->placeMode = this->hasPlaces ? readMode() : this->placeMode;
        this->hasLikeness = bits.ReadFlag();
        this->likenessMode = this->hasLikeness ? readMode() : this->likenessMode;
        this->hasMore = bits.ReadFlag();
    }

    // The steps with the same numbers
    this->last = this->spans.empty() ? this->last : this->spans.back();
    this->spans.clear();
    const bool hasBorders = bits.ReadFlag();
    const size_t kind = bits.Read(2);
    const size_t count = hasBorders ? kind + 1 : (size_t{ 1 } << kind) / 2;
    size_t start = 0;
    for(size_t index = 0; index < count; index++)
    {
        NSpan span;
        span.end = hasBorders ? size_t{ bits.Read(5) } + 1 : (index + 1) * STEP_COUNT / count;
        if(span.end <= start)
        {
            this->spans.clear();
            ThrowDamaged();
        }
        start = span.end;
        this->spans.push_back(span);
    }

    try
    {
        const auto readAll = [this, &bits](NBandTables::NKind numberKind, size_t partCount, NNumbers NSpan::* numbers, int lowest, int highest)
        {
            for(size_t index = 0; index < this->spans.size(); index++)
            {
                const NSpan& before = index > 0 ? this->spans[index - 1] : this->last;
                this->spans[index].*numbers = ReadNumbers(bits, numberKind, partCount, before.*numbers, lowest, highest);
            }
        };
        if(this->hasPlaces)
        {
            const bool isExact = this->placeMode >= SIZE_COUNT;
            const int highest = isExact ? MAX_FINE_PLACE : MAX_PLACE;
            readAll(isExact ? NBandTables::FINE_PLACE : NBandTables::PLACE, PART_COUNTS[this->placeMode % SIZE_COUNT], &NSpan::places, -highest, highest);
        }
        if(this->hasLikeness)
        {
            readAll(NBandTables::LIKENESS, PART_COUNTS[this->likenessMode % SIZE_COUNT], &NSpan::likeness, 0, MAX_LIKENESS);
        }
        this->hasTurns = false;
        if(this->hasMore)
        {
            constexpr quint32 LARGE = 15;
            constexpr quint32 TURNS = 0;
            size_t size = bits.Read(4);
            size += size == LARGE ? bits.Read(8) : 0;
            const size_t moreEnd = bits.GetPos() + size * 8;
            if(size > 0 && bits.Read(2) == TURNS && bits.ReadFlag())
            {
                this->hasTurns = true;
                const size_t turnedCount = TURNED_COUNTS[this->placeMode % SIZE_COUNT];
                for(size_t index = 0; index < this->spans.size(); index++)
                {
                    const NSpan& before = index > 0 ? this->spans[index - 1] : this->last;
                    NSpan& span = this->spans[index];
                    span.turns = ReadNumbers(bits, NBandTables::TURN, turnedCount, before.turns, 0, MAX_TURN);
                    span.wholeTurns = ReadNumbers(bits, NBandTables::WHOLE_TURN, turnedCount, before.wholeTurns, 0, MAX_TURN);
                }
            }
            bits.SetPos(moreEnd);
        }
        if(bits.GetPos() > end)
        {
            ThrowDamaged();
        }
    }
    catch(const NArchiveError&)
    {
        this->spans.clear();
        throw;
    }
}

NStereoParts::NNumbers NStereoParts::ReadNumbers(NBitSpan& bits, NBandTables::NKind kind, size_t count, const NNumbers& before, int lowest, int highest)
{
    const bool isTime = bits.ReadFlag();
    const bool isTurn = kind == NBandTables::TURN || kind == NBandTables::WHOLE_TURN;
    const NBandTables::NBook& book = NBandTables::GetBook(kind, isTime);
    NNumbers numbers{};
    int number = 0;
    for(size_t part = 0; part < count; part++)
    {
        const quint32 symbol = book.code.Read(bits);
        if(symbol == NPrefixCode::NO_SYMBOL)
        {
            ThrowDamaged();
        }
        number = (isTime ? before[part] : number) + static_cast<int>(symbol) + book.lowest;
        number = isTurn ? number % (highest + 1) : number; // a whole circle
        if(number < lowest || number > highest)
        {
            ThrowDamaged();
        }
        numbers[part] = number;
    }
    return numbers;
}

void NStereoParts::Process(const NInput& bands, NOutput& left, NOutput& right)
{
    constexpr quint8 FINE_MODE = 2;
    constexpr quint8 SIZE_COUNT = 3;
    if(this->hasPlaces || this->hasLikeness)
    {
        SetFine((this->hasPlaces && this->placeMode % SIZE_COUNT == FINE_MODE) || (this->hasLikeness && this->likenessMode % SIZE_COUNT == FINE_MODE));
    }
    // The last numbers stay until the end of the packet.
    if(!this->spans.empty())
    {
        this->last = this->spans.back();
    }
    if(this->spans.empty() || this->spans.back().end < STEP_COUNT)
    {
        this->spans.push_back(this->last);
        this->spans.back().end = STEP_COUNT;
    }

    const NSplit& split = GetSplit(this->isFine);
    SplitLow(bands, split);
    MakeOther(split);
    left = {};
    right = {};
    size_t start = 0;
    for(const NSpan& span : this->spans)
    {
        const std::array<NMix, MAX_PARTS> mixes = GetMixes(span, split);
        const float scale = 1.0F / static_cast<float>(span.end - start);
        for(size_t band = 0; band < split.bands.size(); band++)
        {
            const NBandKind& kind = split.bands[band];
            NMix mix = this->lastMixes[kind.part];
            NMix change = mixes[kind.part];
            for(size_t channel = 0; channel < 2; channel++)
            {
                if(kind.isBelow)
                {
                    mix.sound[channel] = std::conj(mix.sound[channel]);
                    mix.other[channel] = std::conj(mix.other[channel]);
                    change.sound[channel] = std::conj(change.sound[channel]);
                    change.other[channel] = std::conj(change.other[channel]);
                }
                change.sound[channel] = (change.sound[channel] - mix.sound[channel]) * scale;
                change.other[channel] = (change.other[channel] - mix.other[channel]) * scale;
            }
            for(size_t step = start; step < span.end; step++)
            {
                for(size_t channel = 0; channel < 2; channel++)
                {
                    mix.sound[channel] += change.sound[channel];
                    mix.other[channel] += change.other[channel];
                }
                const NComplex value = this->sound[band][step];
                const NComplex otherValue = this->other[band][step];
                left[step][kind.source] += mix.sound[0] * value + mix.other[0] * otherValue;
                right[step][kind.source] += mix.sound[1] * value + mix.other[1] * otherValue;
            }
        }
        this->lastMixes = mixes;
        start = span.end;
    }
    this->spans.clear();
}

void NStereoParts::SplitLow(const NInput& bands, const NSplit& split)
{
    for(size_t source = 0; source < this->low.size(); source++)
    {
        std::array<NComplex, LOW_SIZE>& steps = this->low[source];
        // The last steps of the packet before. The ones behind them come again.
        std::copy_n(steps.begin() + STEP_COUNT, MIDDLE, steps.begin());
        for(size_t step = 0; step < INPUT_COUNT; step++)
        {
            steps[MIDDLE + step] = bands[step][source];
        }
    }
    for(size_t band = 0; band < split.bands.size(); band++)
    {
        const NBandKind& kind = split.bands[band];
        for(size_t step = 0; step < STEP_COUNT; step++)
        {
            if(kind.source >= split.lowCount)
            {
                this->sound[band][step] = bands[step][kind.source];
                continue;
            }
            NComplex sum;
            for(size_t tap = 0; tap < FILTER_SIZE; tap++)
            {
                sum += this->low[kind.source][step + tap] * kind.filter[tap];
            }
            this->sound[band][step] = sum;
        }
    }
}

// Makes another sound from the same tones, that is mixed in where both channels are not alike.
void NStereoParts::MakeOther(const NSplit& split)
{
    constexpr float PEAK_FALL = 0.76592833836465F;
    constexpr float SPEED = 0.25F;
    constexpr float MIN_FALL = 1.5F;
    std::array<std::array<float, MAX_PARTS>, STEP_COUNT> gains{}; // less than 1 after a sudden sound
    for(size_t band = 0; band < split.bands.size(); band++)
    {
        for(size_t step = 0; step < STEP_COUNT; step++)
        {
            gains[step][split.bands[band].part] += std::norm(this->sound[band][step]);
        }
    }
    for(std::array<float, MAX_PARTS>& step : gains)
    {
        for(size_t part = 0; part < split.partCount; part++)
        {
            const float power = step[part];
            this->peaks[part] = std::max(this->peaks[part] * PEAK_FALL, power);
            this->powers[part] += SPEED * (power - this->powers[part]);
            this->falls[part] += SPEED * (this->peaks[part] - power - this->falls[part]);
            const float fall = this->falls[part] * MIN_FALL;
            step[part] = fall > this->powers[part] ? this->powers[part] / fall : 1;
        }
    }

    for(size_t band = 0; band < split.bands.size(); band++)
    {
        const NBandKind& kind = split.bands[band];
        std::array<NComplex, MAX_DELAY + STEP_COUNT>& steps = this->delayed[band];
        std::copy_n(steps.end() - MAX_DELAY, MAX_DELAY, steps.begin());
        std::ranges::copy(this->sound[band], steps.begin() + MAX_DELAY);
        for(auto& link : this->links[band])
        {
            std::copy_n(link.end() - LINK_DELAY, LINK_DELAY, link.begin());
        }
        for(size_t step = 0; step < STEP_COUNT; step++)
        {
            NComplex value = steps[MAX_DELAY + step - kind.delay];
            if(kind.hasLinks)
            {
                constexpr std::array<size_t, LINK_COUNT> DELAYS{ 3, 4, 5 };
                value *= kind.turn;
                for(size_t index = 0; index < LINK_COUNT; index++)
                {
                    std::array<NComplex, LINK_DELAY + STEP_COUNT>& link = this->links[band][index];
                    const float weight = kind.weights[index];
                    const NComplex out = link[LINK_DELAY + step - DELAYS[index]] * kind.linkTurns[index] - value * weight;
                    link[LINK_DELAY + step] = value + out * weight;
                    value = out;
                }
            }
            this->other[band][step] = value * gains[step][kind.part];
        }
    }
}

void NStereoParts::SetFine(bool isNowFine)
{
    if(isNowFine == this->isFine)
    {
        return;
    }
    std::array<NMix, MAX_PARTS> mixes{};
    std::array<float, MAX_PARTS> weights{};
    for(size_t part = 0; part < FINE_SOURCES.size(); part++)
    {
        for(const quint8 rough : FINE_SOURCES[part])
        {
            const size_t from = isNowFine ? rough : part;
            const size_t to = isNowFine ? part : rough;
            weights[to] += 1;
            for(size_t channel = 0; channel < 2; channel++)
            {
                mixes[to].sound[channel] += this->lastMixes[from].sound[channel];
                mixes[to].other[channel] += this->lastMixes[from].other[channel];
            }
        }
    }
    for(size_t part = 0; part < MAX_PARTS; part++)
    {
        const float weight = std::max(weights[part], 1.0F);
        for(size_t channel = 0; channel < 2; channel++)
        {
            mixes[part].sound[channel] /= weight;
            mixes[part].other[channel] /= weight;
        }
    }
    this->lastMixes = mixes;
    this->isFine = isNowFine;
    this->delayed.assign(MAX_BANDS, {});
    this->links.assign(MAX_BANDS, {});
    this->peaks = {};
    this->powers = {};
    this->falls = {};
    this->lastTurns = {};
}

std::array<NStereoParts::NMix, NStereoParts::MAX_PARTS> NStereoParts::GetMixes(const NSpan& span, const NSplit& split)
{
    constexpr quint8 SIZE_COUNT = 3;
    constexpr quint8 FINE_MODE = 2;
    constexpr std::array<float, 8> LIKENESS{ 1, 0.937F, 0.84118F, 0.60092F, 0.36764F, 0, -0.589F, -1 };
    constexpr std::array<float, 8> PLACES{ 0, 2, 4, 7, 10, 14, 18, 25 }; // in dB
    constexpr std::array<float, 16> FINE_PLACES{ 0, 2, 4, 6, 8, 10, 13, 16, 19, 22, 25, 30, 35, 40, 45, 50 };
    constexpr float DECIBELS = 20; // for ten times the height of a wave
    constexpr float SQRT_2 = std::numbers::sqrt2_v<float>;
    constexpr float MIN_LIKENESS = 0.05F;
    // Gives each part its number, if there are fewer of them.
    const auto spread = [this](NNumbers numbers, quint8 mode, size_t smallCount)
    {
        const quint8 size = mode % SIZE_COUNT;
        if(size == 0)
        {
            DoubleParts(numbers, smallCount);
        }
        if(this->isFine && size != FINE_MODE)
        {
            MakeFine(numbers);
        }
        return numbers;
    };
    const NNumbers places = spread(span.places, this->placeMode, ROUGH_PARTS / 2);
    const NNumbers likeness = spread(span.likeness, this->likenessMode, ROUGH_PARTS / 2);
    const NNumbers turns = spread(span.turns, this->placeMode, ROUGH_TURNED / 2);
    const NNumbers wholeTurns = spread(span.wholeTurns, this->placeMode, ROUGH_TURNED / 2);

    std::array<NMix, MAX_PARTS> mixes{};
    for(size_t part = 0; part < split.partCount; part++)
    {
        const auto distance = static_cast<size_t>(std::abs(places[part]));
        const float decibels = this->placeMode >= SIZE_COUNT ? FINE_PLACES[distance % FINE_PLACES.size()] : PLACES[distance % PLACES.size()];
        const float ratio = std::pow(10.0F, (places[part] < 0 ? -decibels : decibels) / DECIBELS);
        const float alike = LIKENESS[static_cast<size_t>(likeness[part]) % LIKENESS.size()];
        NMix& mix = mixes[part];
        if(this->likenessMode < SIZE_COUNT)
        {
            const float right = SQRT_2 / std::sqrt(1 + ratio * ratio);
            const float left = ratio * right;
            const float angle = std::acos(alike) / 2;
            const float shift = angle * (right - left) / SQRT_2;
            mix.sound = { left * std::cos(shift + angle), right * std::cos(shift - angle) };
            mix.other = { left * std::sin(shift + angle), right * std::sin(shift - angle) };
        }
        else
        {
            const float enough = std::max(alike, MIN_LIKENESS);
            float angle = std::atan2(2 * ratio * enough, ratio * ratio - 1) / 2;
            angle += angle < 0 ? PI / 2 : 0;
            const float sum = ratio + 1 / ratio;
            const float share = std::sqrt(std::max(1 + (4 * enough * enough - 4) / (sum * sum), 0.0F));
            const float shift = std::atan(std::sqrt((1 - share) / (1 + share)));
            mix.sound = { SQRT_2 * std::cos(angle) * std::cos(shift), SQRT_2 * std::sin(angle) * std::cos(shift) };
            mix.other = { -SQRT_2 * std::sin(angle) * std::sin(shift), SQRT_2 * std::cos(angle) * std::sin(shift) };
        }
        if(this->hasTurns && part < split.turnedCount)
        {
            constexpr float TURN_STEP = PI / 4;
            const auto smooth = [](std::array<NComplex, 2>& before, int number)
            {
                // The turns before count less. They start at 0.
                constexpr float LAST = 0.5F;
                constexpr float OLDER = 0.25F;
                const NComplex now = GetUnit(static_cast<float>(number) * TURN_STEP);
                const NComplex sum = now + before[0] * LAST + before[1] * OLDER;
                before[1] = before[0];
                before[0] = now;
                return sum / std::abs(sum);
            };
            const NComplex whole = smooth(this->lastTurns[part].whole, wholeTurns[part]);
            const NComplex between = whole * std::conj(smooth(this->lastTurns[part].between, turns[part]));
            mix.sound[0] *= whole;
            mix.other[0] *= whole;
            mix.sound[1] *= between;
            mix.other[1] *= between;
        }
    }
    return mixes;
}

}
