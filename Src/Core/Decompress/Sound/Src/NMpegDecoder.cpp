#include "NMpegDecoder.h"

#include "NBitSpan.h"
#include "NMpegBands.h"
#include "NMpegTables.h"

namespace NoAdZip
{

namespace
{

constexpr size_t BANDS = NMpegHead::BAND_COUNT;
constexpr size_t SLOTS = NMpegHead::SLOTS_IN_GRANULE;
constexpr size_t VALUES = NMpegHead::GRANULE_SIZE;
constexpr size_t MAX_CHANNELS = 2;
constexpr size_t WINDOW_COUNT = NMpegBands::WINDOW_COUNT;

using NBlockKind = NMpegHybridFilter::NBlockKind;
using NGranule = NMpegHybridFilter::NGranule;

// What a frame says about one granule of one channel
struct NGranuleInfo
{
    size_t bitCount = 0;
    size_t pairCount = 0;
    int gain = 0;
    quint32 factorCode = 0;
    NBlockKind kind = NMpegHybridFilter::LONG;
    bool isMixed = false;
    std::array<quint8, 3> tables{};
    std::array<quint8, 3> windowGains{};
    std::array<size_t, 2> regionBands{};
    bool isRaised = false;
    bool hasLargeSteps = false;
    bool hasPlainQuads = false;
    quint32 copied = 0; // groups of factors that are the same as in the first granule

    [[nodiscard]] bool IsShort() const
    {
        return this->kind == NMpegHybridFilter::SHORT;
    }
};

struct NSideInfo
{
    size_t borrowed = 0; // bytes of earlier frames
    std::array<std::array<NGranuleInfo, MAX_CHANNELS>, 2> granules;
};

[[nodiscard]] std::optional<NSideInfo> ReadSideInfo(NBitSpan& bits, const NMpegHead& head)
{
    constexpr size_t MAX_PAIRS = VALUES / 2;
    constexpr quint32 FIRST_RAISED = 500; // MPEG 2 has no flag for it
    const bool isFirstVersion = head.version == 1;
    const size_t channelCount = head.GetChannels();
    NSideInfo info;
    info.borrowed = bits.Read(isFirstVersion ? 9 : 8);
    bits.Skip(isFirstVersion ? (channelCount == 1 ? 5 : 3) : channelCount);
    for(size_t channel = 0; channel < channelCount && isFirstVersion; channel++)
    {
        info.granules[1][channel].copied = bits.Read(4);
    }
    for(size_t granule = 0; granule < head.GetGranules(); granule++)
    {
        for(NGranuleInfo& item : std::span(info.granules[granule]).first(channelCount))
        {
            item.bitCount = bits.Read(12);
            item.pairCount = bits.Read(9);
            item.gain = static_cast<int>(bits.Read(8));
            item.factorCode = bits.Read(isFirstVersion ? 4 : 9);
            if(item.pairCount > MAX_PAIRS)
            {
                return std::nullopt;
            }
            if(bits.ReadFlag())
            {
                item.kind = static_cast<NBlockKind>(bits.Read(2));
                item.isMixed = bits.ReadFlag();
                item.tables[0] = static_cast<quint8>(bits.Read(5));
                item.tables[1] = static_cast<quint8>(bits.Read(5));
                std::ranges::generate(item.windowGains, [&bits]
                                      {
                                          return static_cast<quint8>(bits.Read(3));
                                      });
                if(item.kind == NMpegHybridFilter::LONG)
                {
                    return std::nullopt;
                }
                item.regionBands = { item.IsShort() && !item.isMixed ? 9U : 8U, VALUES };
            }
            else
            {
                std::ranges::generate(item.tables, [&bits]
                                      {
                                          return static_cast<quint8>(bits.Read(5));
                                      });
                item.regionBands[0] = bits.Read(4) + 1;
                item.regionBands[1] = item.regionBands[0] + bits.Read(3) + 1;
            }
            item.isRaised = isFirstVersion ? bits.ReadFlag() : item.factorCode >= FIRST_RAISED;
            item.hasLargeSteps = bits.ReadFlag();
            item.hasPlainQuads = bits.ReadFlag();
        }
    }
    return info;
}

// The factors of one channel. In the right channel of some frames they are places between the speakers instead.
struct NFactors
{
    static constexpr quint8 NO_PLACE = 0xFF;

    std::array<quint8, 40> values{};
    std::array<quint8, 40> places{};
};

// Reads groups of numbers. copied: a bit for each group that stays as it is, the first one at the top
void ReadFactorGroups(NBitSpan& bits, std::span<const quint8, 4> counts, std::span<const quint8, 4> sizes, quint32 copied, bool hasPlaces, NFactors& factors)
{
    size_t place = 0;
    for(size_t group = 0; group < counts.size(); group++)
    {
        const bool isCopied = (copied >> (3 - group) & 1) != 0;
        const quint32 highest = (1U << sizes[group]) - 1;
        for(size_t index = 0; index < counts[group]; index++, place++)
        {
            if(!isCopied)
            {
                const quint32 value = bits.Read(sizes[group]);
                factors.values[place] = static_cast<quint8>(value);
                factors.places[place] = hasPlaces && sizes[group] > 0 && value == highest ? NFactors::NO_PLACE : static_cast<quint8>(value);
            }
        }
    }
    std::fill(factors.values.begin() + static_cast<ptrdiff_t>(place), factors.values.end(), quint8{ 0 });
}

void ReadFactors(NBitSpan& bits, const NMpegHead& head, const NGranuleInfo& info, bool isSecond, NFactors& factors)
{
    const size_t kind = !info.IsShort() ? 0 : info.isMixed ? 2
                                                           : 1;
    if(head.version == 1)
    {
        static constexpr std::array<std::array<quint8, 4>, 3> COUNTS{ { { 6, 5, 5, 5 }, { 9, 9, 9, 9 }, { 8, 9, 9, 9 } } };
        const auto [low, high] = NMpegTables::FACTOR_BITS[info.factorCode];
        ReadFactorGroups(bits, COUNTS[kind], std::array<quint8, 4>{ low, low, high, high }, info.IsShort() ? 0 : info.copied, false, factors);
        return;
    }
    // One number stands for four sizes. For the places between the speakers it has another meaning.
    struct NSplit
    {
        std::array<quint8, 4> parts;
        std::array<std::array<quint8, 4>, 3> counts; // for the kinds of blocks
    };
    static constexpr std::array<NSplit, 6> SPLITS{ {
        { { 5, 5, 4, 4 }, { { { 6, 5, 5, 5 }, { 9, 9, 9, 9 }, { 6, 9, 9, 9 } } } },
        { { 5, 5, 4, 1 }, { { { 6, 5, 7, 3 }, { 9, 9, 12, 6 }, { 6, 9, 12, 6 } } } },
        { { 4, 3, 1, 1 }, { { { 11, 10, 0, 0 }, { 18, 18, 0, 0 }, { 15, 18, 0, 0 } } } },
        { { 5, 6, 6, 1 }, { { { 7, 7, 7, 0 }, { 12, 12, 12, 0 }, { 6, 15, 12, 0 } } } },
        { { 4, 4, 4, 1 }, { { { 6, 6, 6, 3 }, { 12, 9, 9, 6 }, { 6, 12, 9, 6 } } } },
        { { 4, 3, 1, 1 }, { { { 8, 8, 5, 0 }, { 15, 12, 9, 0 }, { 6, 18, 9, 0 } } } },
    } };
    constexpr size_t PLACE_SPLITS = 3; // the second half
    const bool hasPlaces = head.mode == NMpegHead::JOINT && (head.modeDetails & 1) != 0 && isSecond;
    quint32 code = info.factorCode >> (hasPlaces ? 1 : 0);
    size_t split = hasPlaces ? PLACE_SPLITS : 0;
    const auto product = [](const NSplit& item)
    {
        return quint32{ item.parts[0] } * item.parts[1] * item.parts[2] * item.parts[3];
    };
    while(split + 1 < SPLITS.size() && code >= product(SPLITS[split]))
    {
        code -= product(SPLITS[split]);
        split++;
    }
    std::array<quint8, 4> sizes{};
    for(size_t part = sizes.size(); part > 0; part--)
    {
        sizes[part - 1] = static_cast<quint8>(code % SPLITS[split].parts[part - 1]);
        code /= SPLITS[split].parts[part - 1];
    }
    ReadFactorGroups(bits, SPLITS[split].counts[kind], sizes, 0, hasPlaces, factors);
}

// Reads the numbers of a granule. Returns how many there are. The rest is zero.
size_t ReadNumbers(NBitSpan& bits, const NGranuleInfo& info, const NMpegBands& list, size_t end, std::array<qint32, VALUES>& numbers)
{
    constexpr quint32 LARGE = 15;
    const auto findStart = [&list](size_t band)
    {
        return band < list.bands.size() ? list.bands[band].start : VALUES;
    };
    const std::array<size_t, 3> ends{ findStart(info.regionBands[0]), findStart(info.regionBands[1]), VALUES };
    numbers.fill(0);
    size_t index = 0;
    for(size_t region = 0; region < ends.size(); region++)
    {
        const size_t regionEnd = std::min(ends[region], info.pairCount * 2);
        const size_t table = info.tables[region];
        if(NMpegTables::GetPairs(table).IsEmpty() || table == 0)
        {
            index = std::max(index, regionEnd);
            continue;
        }
        const NPrefixCode& code = NMpegTables::GetPairs(table);
        const unsigned moreBits = NMpegTables::MORE_BITS[table];
        for(; index < regionEnd && bits.GetPos() < end; index += 2)
        {
            const quint32 pair = code.Read(bits);
            quint32 first = pair >> 4;
            quint32 second = pair & 0xF;
            first += first == LARGE && moreBits > 0 ? bits.Read(moreBits) : 0;
            numbers[index] = static_cast<qint32>(first != 0 && bits.ReadFlag() ? 0U - first : first);
            second += second == LARGE && moreBits > 0 ? bits.Read(moreBits) : 0;
            numbers[index + 1] = static_cast<qint32>(second != 0 && bits.ReadFlag() ? 0U - second : second);
        }
    }
    const NPrefixCode& quads = NMpegTables::GetQuads(info.hasPlainQuads);
    while(index + 4 <= VALUES && bits.GetPos() < end)
    {
        const quint32 quad = quads.Read(bits);
        if(bits.GetPos() > end)
        {
            break; // The bits that are left have no meaning.
        }
        for(int place = 3; place >= 0; place--)
        {
            const qint32 size = static_cast<qint32>(quad >> place & 1);
            numbers[index++] = size != 0 && bits.ReadFlag() ? -size : size;
        }
    }
    return index;
}

// The number to the power of 4/3, with its sign
[[nodiscard]] float Expand(qint32 number)
{
    constexpr size_t TABLE_SIZE = 8207; // 15 and 13 more bits
    static const std::vector<float> TABLE = []
    {
        std::vector<float> table(TABLE_SIZE);
        for(size_t index = 0; index < table.size(); index++)
        {
            table[index] = static_cast<float>(std::pow(static_cast<double>(index), 4.0 / 3));
        }
        return table;
    }();
    const float value = TABLE[static_cast<size_t>(std::abs(number))];
    return number < 0 ? -value : value;
}

// 2^(quarters / 4)
[[nodiscard]] float GetPower(int quarters)
{
    static const std::array<float, 4> PARTS{ 1, static_cast<float>(std::exp2(0.25)), static_cast<float>(std::exp2(0.5)), static_cast<float>(std::exp2(0.75)) };
    return std::ldexp(PARTS[static_cast<size_t>(quarters & 3)], quarters >> 2);
}

void Scale(const std::array<qint32, VALUES>& numbers, size_t used, const NGranuleInfo& info, const NMpegBands& list, const NFactors& factors, NGranule& values)
{
    constexpr int NO_GAIN = 210;
    constexpr int WINDOW_STEP = 8;
    const int step = info.hasLargeSteps ? 4 : 2;
    values.fill(0);
    for(size_t band = 0; band < list.bands.size(); band++)
    {
        const NMpegBands::NBand& place = list.bands[band];
        if(place.start >= used)
        {
            break;
        }
        const int raised = info.isRaised && !info.IsShort() ? NMpegTables::RAISED[band] : 0;
        const int windowGain = band >= list.longCount ? info.windowGains[place.window] * WINDOW_STEP : 0;
        const float factor = GetPower(info.gain - NO_GAIN - windowGain - step * (factors.values[band] + raised));
        for(size_t index = place.start; index < place.start + place.size; index++)
        {
            values[index] = numbers[index] == 0 ? 0 : Expand(numbers[index]) * factor;
        }
    }
}

// Mixes the middle and the side back to left and right.
void MixMiddle(std::span<float> left, std::span<float> right)
{
    constexpr float HALF_ROOT = 0.70710678F;
    for(size_t index = 0; index < left.size(); index++)
    {
        const float middle = left[index];
        const float side = right[index];
        left[index] = (middle + side) * HALF_ROOT;
        right[index] = (middle - side) * HALF_ROOT;
    }
}

// Above the last sound of the right channel, the left one holds both, and the factors say where it comes from.
void MixPlaces(const NMpegHead& head, const NGranuleInfo& info, const NMpegBands& list, NFactors& factors, NGranule& left, NGranule& right)
{
    constexpr quint8 MAX_PLACE = 7;
    constexpr quint8 MIDDLE = 3;
    const bool hasMiddle = (head.modeDetails & 2) != 0;
    const size_t count = list.bands.size();
    const size_t windowCount = info.IsShort() ? WINDOW_COUNT : 1;
    std::array<ptrdiff_t, WINDOW_COUNT> last{ -1, -1, -1 }; // band with sound
    for(size_t band = 0; band < count; band++)
    {
        const std::span<const float> part = std::span(right).subspan(list.bands[band].start, list.bands[band].size);
        const bool hasSound = std::ranges::any_of(part, [](float value)
                                                  {
                                                      return value != 0;
                                                  });
        if(hasSound)
        {
            last[list.bands[band].window] = static_cast<ptrdiff_t>(band);
        }
    }
    if(list.longCount > 0)
    {
        last.fill(std::ranges::max(last));
    }
    // The last band has no place of its own.
    for(size_t window = 0; window < windowCount; window++)
    {
        const size_t band = count - windowCount + window;
        const size_t previous = band - windowCount;
        const quint8 usual = head.version == 1 ? MIDDLE : 0;
        factors.places[band] = last[window] >= static_cast<ptrdiff_t>(previous) ? usual : factors.places[previous];
    }
    for(size_t band = 0; band < count; band++)
    {
        const std::span<float> leftPart = std::span(left).subspan(list.bands[band].start, list.bands[band].size);
        const std::span<float> rightPart = std::span(right).subspan(list.bands[band].start, list.bands[band].size);
        const quint8 place = factors.places[band];
        const bool hasPlace = static_cast<ptrdiff_t>(band) > last[list.bands[band].window] && (head.version == 1 ? place < MAX_PLACE : place != NFactors::NO_PLACE);
        if(!hasPlace)
        {
            if(hasMiddle)
            {
                MixMiddle(leftPart, rightPart);
            }
            continue;
        }
        float leftShare = 1;
        float rightShare = 1;
        if(head.version == 1)
        {
            const double tangent = std::tan(std::numbers::pi / 12 * place);
            leftShare = place == MAX_PLACE - 1 ? 1 : static_cast<float>(tangent / (1 + tangent));
            rightShare = 1 - leftShare;
        }
        else
        {
            const float lower = GetPower(-((place + 1) / 2) * ((info.factorCode & 1) != 0 ? 2 : 1));
            leftShare = (place & 1) != 0 ? lower : 1;
            rightShare = (place & 1) != 0 ? 1 : lower;
        }
        for(size_t index = 0; index < leftPart.size(); index++)
        {
            rightPart[index] = leftPart[index] * rightShare;
            leftPart[index] *= leftShare;
        }
    }
}

// Puts the numbers of the three windows in turn.
void Interleave(const NMpegBands& list, NGranule& values)
{
    const NGranule old = values;
    for(size_t band = list.longCount; band < list.bands.size(); band++)
    {
        const NMpegBands::NBand& place = list.bands[band];
        const size_t start = place.start - place.window * place.size;
        for(size_t index = 0; index < place.size; index++)
        {
            values[start + index * WINDOW_COUNT + place.window] = old[place.start + index];
        }
    }
}

// Takes back the overlap of neighboring bands.
void RemoveAliases(NGranule& values, size_t bandCount)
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
    for(size_t band = 1; band < bandCount; band++)
    {
        for(size_t index = 0; index < TURNS.size(); index++)
        {
            float& below = values[band * SLOTS - 1 - index];
            float& above = values[band * SLOTS + index];
            const float oldBelow = below;
            below = oldBelow * TURNS[index].first - above * TURNS[index].second;
            above = above * TURNS[index].first + oldBelow * TURNS[index].second;
        }
    }
}

// The older layers store the samples of the bands themselves. Each item tells how many bits the samples of a band have.
struct NLevel
{
    quint16 steps = 0;    // different values, or 0 for silence
    quint8 bits = 0;      // of one sample, or of three
    bool isGroup = false; // three samples share a number
};

[[nodiscard]] NLevel MakeLevel(unsigned bits)
{
    return { static_cast<quint16>((1U << bits) - 1), static_cast<quint8>(bits), false };
}

// How the bands of layer 2 are stored
struct NLevelRow
{
    quint8 codeBits = 0;
    std::vector<NLevel> levels; // by code
};

[[nodiscard]] std::span<const NLevelRow> GetLevelRows(const NMpegHead& head)
{
    // For each band: the size of the code, and the levels. The first ones take three samples together.
    static const std::array<std::vector<NLevelRow>, 5> TABLES = []
    {
        constexpr unsigned GROUP_3 = 17;
        constexpr unsigned GROUP_5 = 18;
        constexpr unsigned GROUP_9 = 19;
        const auto make = [](quint8 codeBits, const std::vector<unsigned>& kinds)
        {
            NLevelRow row;
            row.codeBits = codeBits;
            for(const unsigned kind : kinds)
            {
                row.levels.push_back(kind == 0 ? NLevel() : kind == GROUP_3 ? NLevel{ 3, 5, true }
                                                        : kind == GROUP_5   ? NLevel{ 5, 7, true }
                                                        : kind == GROUP_9   ? NLevel{ 9, 10, true }
                                                                            : MakeLevel(kind));
            }
            return row;
        };
        const NLevelRow fine = make(4, { 0, 17, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 });
        const NLevelRow usual = make(4, { 0, 17, 18, 3, 19, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 16 });
        const NLevelRow coarse = make(3, { 0, 17, 18, 3, 19, 4, 5, 16 });
        const NLevelRow coarsest = make(2, { 0, 17, 18, 16 });
        const NLevelRow low = make(4, { 0, 17, 18, 19, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 });
        const NLevelRow lowHigh = make(3, { 0, 17, 18, 19, 4, 5, 6, 7 });
        const NLevelRow later = make(4, { 0, 17, 18, 3, 19, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14 });
        const NLevelRow laterMiddle = make(3, { 0, 17, 18, 19, 4, 5, 6, 7 });
        const NLevelRow laterHigh = make(2, { 0, 17, 18, 19 });
        std::array<std::vector<NLevelRow>, 5> tables;
        const auto fill = [](std::vector<NLevelRow>& table, size_t count, const NLevelRow& row)
        {
            table.insert(table.end(), count, row);
        };
        for(const size_t index : { 0, 1 }) // 27 and 30 bands
        {
            fill(tables[index], 3, fine);
            fill(tables[index], 8, usual);
            fill(tables[index], 12, coarse);
            fill(tables[index], index == 0 ? 4 : 7, coarsest);
        }
        for(const size_t index : { 2, 3 }) // 8 and 12 bands
        {
            fill(tables[index], 2, low);
            fill(tables[index], index == 2 ? 6 : 10, lowHigh);
        }
        fill(tables[4], 4, later);
        fill(tables[4], 7, laterMiddle);
        fill(tables[4], 19, laterHigh);
        return tables;
    }();
    constexpr quint32 LOW = 48;
    constexpr quint32 HIGH = 96;
    constexpr size_t LATER_TABLE = 4;
    constexpr quint8 RATE_48 = 1;
    constexpr quint8 RATE_32 = 2;
    const quint32 bitrate = head.GetBitrate() / head.GetChannels();
    size_t table = LATER_TABLE;
    if(head.version == 1 && bitrate <= LOW)
    {
        table = head.rateIndex == RATE_32 ? 3 : 2;
    }
    else if(head.version == 1)
    {
        table = bitrate >= HIGH && head.rateIndex != RATE_48 ? 1 : 0;
    }
    return TABLES[table];
}

// How loud a band is
[[nodiscard]] float GetLoudness(quint32 code)
{
    constexpr double STEPS = 3; // until it halves
    return static_cast<float>(std::exp2(1 - code / STEPS));
}

}

struct NMpegDecoder::NState
{
    void DecodeThird(const NMpegHead& head, std::span<const quint8> data, std::vector<std::vector<float>>& sound);
    void DecodeOlder(const NMpegHead& head, std::span<const quint8> data, std::vector<std::vector<float>>& sound);

    std::vector<quint8> reservoir; // the end of the earlier frames
    std::array<NMpegHybridFilter, MAX_CHANNELS> hybrids;
    std::array<NMpegBandFilter, MAX_CHANNELS> filters;
};

NMpegDecoder::NMpegDecoder(unsigned channelCount)
    : channelCount(channelCount)
    , state(std::make_unique<NState>())
{
}

NMpegDecoder::~NMpegDecoder() = default;

void NMpegDecoder::Decode(std::span<const quint8> frame, NSampleSource::NSamples& out)
{
    const std::optional<NMpegHead> head = NMpegHead::Read(frame);
    if(!head)
    {
        return;
    }
    // The bands for each channel, one time slot after the other
    std::vector<std::vector<float>> sound(head->GetChannels(), std::vector<float>(head->GetCount()));
    const size_t start = std::min(frame.size(), NMpegHead::SIZE + (head->hasCrc ? NMpegHead::CRC_SIZE : 0));
    if(head->layer == 3)
    {
        this->state->DecodeThird(*head, frame.subspan(start), sound);
    }
    else
    {
        this->state->DecodeOlder(*head, frame.subspan(start), sound);
    }

    const size_t outStart = out.size();
    out.resize(outStart + size_t{ head->GetCount() } * this->channelCount);
    std::array<std::array<float, BANDS>, MAX_CHANNELS> samples{};
    for(size_t pos = 0; pos < head->GetCount(); pos += BANDS)
    {
        for(size_t channel = 0; channel < sound.size(); channel++)
        {
            this->state->filters[channel].Process(std::span(std::as_const(sound[channel])).subspan(pos).first<BANDS>(), samples[channel]);
        }
        for(size_t index = 0; index < BANDS; index++)
        {
            for(unsigned channel = 0; channel < this->channelCount; channel++)
            {
                constexpr float SCALE = 32768;
                // A file can change between one and two channels.
                const float sample = this->channelCount == 1 && sound.size() == 2 ? (samples[0][index] + samples[1][index]) / 2 : samples[std::min<size_t>(channel, sound.size() - 1)][index];
                out[outStart + (pos + index) * this->channelCount + channel] = static_cast<qint32>(std::lrint(std::clamp(sample * SCALE, -SCALE, SCALE - 1)));
            }
        }
    }
}

void NMpegDecoder::NState::DecodeThird(const NMpegHead& head, std::span<const quint8> data, std::vector<std::vector<float>>& sound)
{
    const size_t sideSize = std::min(head.GetSideSize(), data.size());
    NBitSpan sideBits(data.first(sideSize));
    const std::optional<NSideInfo> info = ReadSideInfo(sideBits, head);
    const std::span<const quint8> own = data.subspan(sideSize);
    const bool hasAll = info && info->borrowed <= this->reservoir.size();
    std::vector<quint8> packed;
    if(hasAll)
    {
        packed.assign(this->reservoir.end() - static_cast<ptrdiff_t>(info->borrowed), this->reservoir.end());
        packed.insert(packed.end(), own.begin(), own.end());
    }
    this->reservoir.insert(this->reservoir.end(), own.begin(), own.end());
    if(this->reservoir.size() > MAX_BORROWED)
    {
        this->reservoir.erase(this->reservoir.begin(), this->reservoir.end() - static_cast<ptrdiff_t>(MAX_BORROWED));
    }

    const size_t channelCount = head.GetChannels();
    const bool isJoint = head.mode == NMpegHead::JOINT;
    NBitSpan bits(packed);
    std::array<NFactors, MAX_CHANNELS> factors;
    for(size_t granule = 0; granule < head.GetGranules(); granule++)
    {
        std::array<NGranule, MAX_CHANNELS> values{};
        std::array<const NMpegBands*, MAX_CHANNELS> lists{};
        for(size_t channel = 0; channel < channelCount; channel++)
        {
            const NGranuleInfo item = info ? info->granules[granule][channel] : NGranuleInfo();
            lists[channel] = &NMpegBands::Get(head.GetTableIndex(), item.IsShort(), item.isMixed);
            const size_t end = bits.GetPos() + item.bitCount;
            if(!hasAll || end > bits.GetSize())
            {
                continue; // the start of the sound is missing, or damaged
            }
            ReadFactors(bits, head, item, channel == 1, factors[channel]);
            std::array<qint32, VALUES> numbers{};
            const size_t used = ReadNumbers(bits, item, *lists[channel], end, numbers);
            Scale(numbers, used, item, *lists[channel], factors[channel], values[channel]);
            bits.SetPos(end);
        }
        if(isJoint && (head.modeDetails & 1) != 0)
        {
            MixPlaces(head, info ? info->granules[granule][1] : NGranuleInfo(), *lists[1], factors[1], values[0], values[1]);
        }
        else if(isJoint && head.modeDetails != 0)
        {
            MixMiddle(values[0], values[1]);
        }
        for(size_t channel = 0; channel < channelCount; channel++)
        {
            const NGranuleInfo item = info ? info->granules[granule][channel] : NGranuleInfo();
            const NMpegBands& mixed = NMpegBands::Get(head.GetTableIndex(), true, true);
            const size_t longBands = item.isMixed ? mixed.bands[mixed.longCount].start / SLOTS : 0;
            if(item.IsShort())
            {
                Interleave(*lists[channel], values[channel]);
            }
            RemoveAliases(values[channel], item.IsShort() ? longBands : BANDS);
            NGranule times;
            this->hybrids[channel].Process(values[channel], item.kind, longBands, times);
            std::ranges::copy(times, sound[channel].begin() + static_cast<ptrdiff_t>(granule * VALUES));
        }
    }
}

void NMpegDecoder::NState::DecodeOlder(const NMpegHead& head, std::span<const quint8> data, std::vector<std::vector<float>>& sound)
{
    constexpr size_t SLOTS_IN_PART = 12;
    constexpr size_t PARTS = 3; // of layer 2, with a loudness each
    constexpr size_t BOUND_STEP = 4;
    constexpr unsigned CODE_BITS = 4;
    constexpr unsigned LOUDNESS_BITS = 6;
    constexpr quint32 MAX_LEVEL = 15;
    const bool isFirst = head.layer == 1;
    const size_t channelCount = head.GetChannels();
    const std::span<const NLevelRow> rows = isFirst ? std::span<const NLevelRow>() : GetLevelRows(head);
    const size_t bandCount = isFirst ? BANDS : rows.size();
    // Above this band, both channels have the same samples with a loudness of their own.
    const size_t bound = head.mode == NMpegHead::JOINT ? std::min(bandCount, (head.modeDetails + size_t{ 1 }) * BOUND_STEP) : bandCount;
    NBitSpan bits(data);
    std::array<std::array<NLevel, BANDS>, MAX_CHANNELS> levels{};
    std::array<std::array<std::array<float, PARTS>, BANDS>, MAX_CHANNELS> loudness{};
    for(size_t band = 0; band < bandCount; band++)
    {
        for(size_t channel = 0; channel < channelCount; channel++)
        {
            if(channel > 0 && band >= bound)
            {
                levels[channel][band] = levels[0][band];
                continue;
            }
            const quint32 code = bits.Read(isFirst ? CODE_BITS : rows[band].codeBits);
            levels[channel][band] = !isFirst ? rows[band].levels[code] : code == 0 || code == MAX_LEVEL ? NLevel()
                                                                                                        : MakeLevel(code + 1);
        }
    }
    std::array<std::array<quint32, BANDS>, MAX_CHANNELS> shared{}; // which parts have the same loudness
    for(size_t band = 0; band < bandCount && !isFirst; band++)
    {
        for(size_t channel = 0; channel < channelCount; channel++)
        {
            shared[channel][band] = levels[channel][band].steps == 0 ? 0 : bits.Read(2);
        }
    }
    for(size_t band = 0; band < bandCount; band++)
    {
        for(size_t channel = 0; channel < channelCount; channel++)
        {
            std::array<float, PARTS>& parts = loudness[channel][band];
            if(levels[channel][band].steps == 0)
            {
                continue;
            }
            // For each way: the number that each part uses
            static constexpr std::array<std::array<quint8, PARTS>, 4> WAYS{ { { 0, 1, 2 }, { 0, 0, 1 }, { 0, 0, 0 }, { 0, 1, 1 } } };
            const std::array<quint8, PARTS>& way = WAYS[isFirst ? 2 : shared[channel][band]];
            std::array<float, PARTS> read{};
            for(size_t index = 0; index <= *std::ranges::max_element(way); index++)
            {
                read[index] = GetLoudness(bits.Read(LOUDNESS_BITS));
            }
            for(size_t part = 0; part < PARTS; part++)
            {
                parts[part] = read[way[part]];
            }
        }
    }
    const size_t slotCount = head.GetCount() / BANDS;
    const size_t groupSize = isFirst ? 1 : 3;
    for(size_t slot = 0; slot < slotCount; slot += groupSize)
    {
        for(size_t band = 0; band < bandCount; band++)
        {
            std::array<float, 3> read{};
            for(size_t channel = 0; channel < channelCount; channel++)
            {
                const NLevel& level = levels[channel][band];
                if(level.steps == 0)
                {
                    continue;
                }
                if(channel == 0 || band < bound)
                {
                    const auto center = [&level](quint32 value)
                    {
                        return static_cast<float>(static_cast<qint32>(value) - level.steps / 2) * 2 / level.steps;
                    };
                    quint32 group = level.isGroup ? bits.Read(level.bits) : 0;
                    for(float& value : std::span(read).first(groupSize))
                    {
                        value = center(level.isGroup ? group % level.steps : bits.Read(level.bits));
                        group /= level.steps;
                    }
                }
                const float factor = loudness[channel][band][isFirst ? 0 : slot / SLOTS_IN_PART];
                for(size_t index = 0; index < groupSize; index++)
                {
                    sound[channel][(slot + index) * BANDS + band] = read[index] * factor;
                }
            }
        }
    }
    if(bits.IsPastEnd())
    {
        for(std::vector<float>& values : sound)
        {
            std::ranges::fill(values, 0.0F);
        }
    }
}

}
