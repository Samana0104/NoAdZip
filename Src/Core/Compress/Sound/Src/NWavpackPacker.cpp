#include "NWavpackPacker.h"

#include "NByteBuilder.h"
#include "NLsbBitWriter.h"
#include "NWavpackBlock.h"
#include "NWavpackDsdPacker.h"
#include "NWavpackModel.h"

namespace NoAdZip
{

namespace
{

using NSamples = NWavpackPacker::NSamples;
using NMedians = std::array<NWavpackMedians, 2>;

constexpr size_t LEARN_COUNT = 2048; // samples at the start that a first try uses to find out how the block begins
constexpr quint32 ALL_ONES = ~0U;

[[nodiscard]] quint32 GetSize(qint32 sample)
{
    return static_cast<quint32>(sample < 0 ? ~sample : sample);
}

// Writes the differences between the prediction and the samples.
class NNumberWriter final
{
public:
    explicit NNumberWriter(const NMedians& medians)
        : medians(medians)
    {
    }

    void Write(std::span<const qint32> numbers, size_t channelCount)
    {
        size_t index = 0;
        bool isAfterRun = false;
        while(index < numbers.size())
        {
            const bool isFree = !this->hasOne && !this->hasZero;
            if(isFree && !isAfterRun && this->medians[0].IsQuiet() && this->medians[1].IsQuiet())
            {
                const auto start = numbers.begin() + static_cast<ptrdiff_t>(index);
                const size_t zeros = static_cast<size_t>(std::find_if(start, numbers.end(), [](qint32 number)
                                                                      {
                                                                          return number != 0;
                                                                      }) -
                                                         start);
                WriteCount(static_cast<quint32>(zeros));
                if(zeros > 0)
                {
                    this->medians = {};
                    index += zeros;
                    isAfterRun = true;
                    continue;
                }
            }
            isAfterRun = false;
            WriteNumber(numbers, index, channelCount);
            index++;
        }
    }

    // The bits with an even number of bytes
    [[nodiscard]] std::vector<quint8> Finish()
    {
        constexpr unsigned GROUP = 16;
        const unsigned rest = static_cast<unsigned>(this->bits.GetBitCount() % GROUP);
        this->bits.Write((1U << ((GROUP - rest) % GROUP)) - 1, (GROUP - rest) % GROUP);
        this->bits.Align();
        std::vector<quint8> bytes = std::move(this->bits.GetBytes());
        return bytes;
    }

    [[nodiscard]] const NMedians& GetMedians() const
    {
        return this->medians;
    }

private:
    void WriteNumber(std::span<const qint32> numbers, size_t index, size_t channelCount)
    {
        constexpr quint32 LIMIT = 16;
        NWavpackMedians& median = this->medians[index % channelCount];
        const quint32 value = GetSize(numbers[index]);
        // How far the number is above the usual ones
        quint32 steps = 0;
        quint32 low = 0;
        quint32 range = median.Get(0);
        for(size_t place = 0; place < 2 && value - low >= range; place++)
        {
            low += range;
            median.Raise(place);
            steps++;
            range = median.Get(place + 1);
        }
        if(steps == 2 && value - low >= range)
        {
            const quint32 more = (value - low) / range;
            low += more * range;
            steps += more;
            median.Raise(2);
        }
        else
        {
            median.Lower(steps);
        }

        // The code also tells if the next number is above the first level.
        if(this->hasZero)
        {
            this->hasZero = false;
        }
        else
        {
            const bool isNextHigh = index + 1 < numbers.size() && GetSize(numbers[index + 1]) >= this->medians[(index + 1) % channelCount].Get(0);
            const quint32 ones = (steps - (this->hasOne ? 1 : 0)) * 2 + (isNextHigh ? 1 : 0);
            this->hasOne = isNextHigh;
            this->hasZero = !isNextHigh;
            this->bits.Write((1U << std::min(ones, LIMIT)) - 1, std::min(ones, LIMIT) + 1);
            if(ones >= LIMIT)
            {
                WriteCount(ones - LIMIT);
            }
        }
        WriteBelow(value - low, range - 1);
        this->bits.Write(numbers[index] < 0 ? 1 : 0, 1);
    }

    // A number without a limit
    void WriteCount(quint32 value)
    {
        const unsigned size = static_cast<unsigned>(std::bit_width(value));
        this->bits.Write(static_cast<quint32>((1ULL << size) - 1), size);
        this->bits.Write(0, 1);
        if(size > 1)
        {
            this->bits.Write(value - (1U << (size - 1)), size - 1);
        }
    }

    // A number from 0 to last. The smaller ones take one bit less.
    void WriteBelow(quint32 value, quint32 last)
    {
        if(last == 0)
        {
            return;
        }
        const unsigned size = static_cast<unsigned>(std::bit_width(last));
        const quint32 shortCount = static_cast<quint32>((1ULL << size) - last - 1);
        if(value < shortCount)
        {
            this->bits.Write(value, size - 1);
        }
        else
        {
            const quint32 code = value + shortCount;
            this->bits.Write(code >> 1, size - 1);
            this->bits.Write(code & 1, 1);
        }
    }

    NLsbBitWriter bits;
    NMedians medians;
    bool hasOne = false;
    bool hasZero = false;
};

void AddPart(NByteBuilder& parts, NWavpackBlock::NPartKind kind, std::span<const quint8> data)
{
    constexpr size_t MAX_SHORT = 255;
    constexpr quint8 IS_ODD = 0x40;
    constexpr quint8 HAS_LONG_SIZE = 0x80;
    const size_t words = (data.size() + 1) / 2;
    const bool isLong = words > MAX_SHORT;
    parts.AddU8(static_cast<quint8>(kind | (data.size() % 2 != 0 ? IS_ODD : 0) | (isLong ? HAS_LONG_SIZE : 0)));
    parts.AddU8(static_cast<quint8>(words));
    if(isLong)
    {
        parts.AddLe(static_cast<quint16>(words >> 8));
    }
    parts.AddBytes(data);
    if(data.size() % 2 != 0)
    {
        parts.AddU8(0);
    }
}

void AddPart(NByteBuilder& parts, NWavpackBlock::NPartKind kind, const QByteArray& data)
{
    AddPart(parts, kind, std::span(reinterpret_cast<const quint8*>(data.constData()), static_cast<size_t>(data.size())));
}

// One way to predict a block
struct NPlan
{
    std::span<const qint8> terms;
    int step = 2; // how fast the weights change
    bool isJoint = false;
};

// The parts for the prediction and the numbers
[[nodiscard]] std::vector<quint8> PackNumbers(NSamples samples, size_t channelCount, const NPlan& plan)
{
    constexpr int TERM_ZERO = 5;
    constexpr int STEP_SHIFT = 5;
    constexpr int TERM_MASK = 0x1F;
    if(plan.isJoint)
    {
        for(size_t index = 0; index < samples.size(); index += 2)
        {
            samples[index] -= samples[index + 1];
            samples[index + 1] += samples[index] >> 1;
        }
    }
    const size_t learned = std::min(samples.size(), LEARN_COUNT * channelCount);
    QByteArray terms;
    QByteArray weights;
    for(const qint8 term : plan.terms)
    {
        if(term < 0 && channelCount == 1)
        {
            continue;
        }
        NWavpackPrediction prediction(term, plan.step);
        NSamples start(samples.begin(), samples.begin() + static_cast<ptrdiff_t>(learned));
        prediction.Pack(start, channelCount);
        prediction.ForgetPast();
        weights += prediction.StoreWeights(channelCount);
        terms.append(static_cast<char>(((term + TERM_ZERO) & TERM_MASK) | plan.step << STEP_SHIFT));
        prediction.Pack(samples, channelCount);
    }

    NNumberWriter first{ NMedians{} };
    first.Write(std::span(samples).first(learned), channelCount);
    NMedians medians;
    NByteBuilder sizes;
    for(size_t channel = 0; channel < channelCount; channel++)
    {
        for(size_t place = 0; place < medians[channel].values.size(); place++)
        {
            const int logarithm = NWavpackPower::GetLogarithm(first.GetMedians()[channel].values[place]);
            sizes.AddLe(static_cast<quint16>(logarithm));
            medians[channel].values[place] = static_cast<quint32>(NWavpackPower::Get(logarithm));
        }
    }
    NNumberWriter writer(medians);
    writer.Write(samples, channelCount);

    NByteBuilder parts;
    AddPart(parts, NWavpackBlock::TERMS, terms);
    AddPart(parts, NWavpackBlock::WEIGHTS, weights);
    AddPart(parts, NWavpackBlock::PAST_SAMPLES, QByteArray()); // none, but some programs need the part
    AddPart(parts, NWavpackBlock::SIZES, sizes.GetBytes());
    AddPart(parts, NWavpackBlock::BITS, writer.Finish());
    return parts.GetBytes();
}

// Guesses if the difference between the channels takes fewer bits than both of them.
[[nodiscard]] bool IsJointBetter(const NSamples& samples)
{
    double apart = 0;
    double joint = 0;
    quint64 leftSum = 1;
    quint64 rightSum = 1;
    quint64 middleSum = 1;
    quint64 sideSum = 1;
    for(size_t index = 4; index < samples.size(); index += 2)
    {
        const auto bend = [&samples, index](size_t channel)
        {
            return qint64{ samples[index + channel] } - 2 * qint64{ samples[index + channel - 2] } + samples[index + channel - 4];
        };
        const qint64 left = bend(0);
        const qint64 right = bend(1);
        leftSum += static_cast<quint64>(std::abs(left));
        rightSum += static_cast<quint64>(std::abs(right));
        middleSum += static_cast<quint64>(std::abs((left + right) / 2));
        sideSum += static_cast<quint64>(std::abs(left - right));
    }
    apart = std::log2(static_cast<double>(leftSum)) + std::log2(static_cast<double>(rightSum));
    joint = std::log2(static_cast<double>(middleSum)) + std::log2(static_cast<double>(sideSum));
    return joint < apart;
}

[[nodiscard]] std::vector<quint8> PackBest(const NSamples& samples, size_t channelCount, NPackLevel level, bool& isJoint)
{
    static constexpr std::array<qint8, 2> FAST{ 18, 17 };
    static constexpr std::array<qint8, 5> USUAL{ 18, 18, 2, 17, 3 };
    static constexpr std::array<qint8, 10> HIGH{ 18, 18, 18, -2, 2, 3, 5, -1, 17, 4 };
    static constexpr std::array<qint8, 16> HIGHEST{ 18, 18, 2, 3, -2, 18, 2, 4, 7, 5, 3, 6, 8, -1, 18, 2 };
    const bool isJointBetter = channelCount == 2 && IsJointBetter(samples);
    std::vector<NPlan> plans;
    if(level == NPackLevel::FAST)
    {
        plans.push_back({ FAST, 2, isJointBetter });
    }
    else if(level == NPackLevel::NORMAL)
    {
        plans.push_back({ USUAL, 2, isJointBetter });
        plans.push_back({ HIGH, 2, isJointBetter });
    }
    else
    {
        for(const std::span<const qint8> terms : { std::span<const qint8>(HIGH), std::span<const qint8>(HIGHEST) })
        {
            for(const int step : { 1, 2, 3 })
            {
                plans.push_back({ terms, step, false });
                if(channelCount == 2)
                {
                    plans.push_back({ terms, step, true });
                }
            }
        }
    }
    std::vector<quint8> best;
    for(const NPlan& plan : plans)
    {
        std::vector<quint8> parts = PackNumbers(samples, channelCount, plan);
        if(best.empty() || parts.size() < best.size())
        {
            best = std::move(parts);
            isJoint = plan.isJoint;
        }
    }
    return best;
}

[[nodiscard]] quint32 GetCrc(const NSamples& samples)
{
    quint32 crc = ALL_ONES;
    for(const qint32 sample : samples)
    {
        crc = crc * 3 + static_cast<quint32>(sample);
    }
    return crc;
}

// Bits that do not fit into the prediction, with a checksum of the samples in front
[[nodiscard]] std::vector<quint8> MakeMoreBits(NLsbBitWriter& bits, quint32 crc)
{
    bits.Align();
    NByteBuilder more;
    more.AddLe(crc);
    more.AddBytes(bits.GetBytes());
    more.Pad(2);
    return more.GetBytes();
}

// Cuts the end of samples with more than 24 bits. Returns the parts for it.
[[nodiscard]] std::vector<quint8> CutLarge(NSamples& samples, unsigned cutBits)
{
    quint32 crc = ALL_ONES;
    NLsbBitWriter bits;
    for(qint32& sample : samples)
    {
        const quint32 value = static_cast<quint32>(sample);
        crc = crc * 9 + (value & 0xFFFF) * 3 + (value >> 16);
        bits.Write(value & ((1U << cutBits) - 1), cutBits);
        sample >>= cutBits;
    }
    NByteBuilder parts;
    AddPart(parts, NWavpackBlock::LARGE_INFO, std::array<quint8, 4>{ static_cast<quint8>(cutBits), 0, 0, 0 });
    AddPart(parts, NWavpackBlock::MORE_BITS, MakeMoreBits(bits, crc));
    return parts.GetBytes();
}

// Turns floating point numbers into whole ones. What gets lost goes into a part of its own.
class NFloatCutter final
{
public:
    // Returns the parts for the rest.
    [[nodiscard]] static std::vector<quint8> Cut(NSamples& samples)
    {
        quint32 maxExponent = 0;
        for(const qint32 sample : samples)
        {
            const quint32 exponent = GetExponent(sample);
            maxExponent = exponent == MAX_EXPONENT ? maxExponent : std::max(maxExponent, exponent);
        }
        quint32 flags = 0;
        quint32 used = 0; // all bits of the whole numbers
        bool hasZeroEnd = false;
        bool hasOneEnd = false;
        bool hasMixedEnd = false;
        for(const qint32 sample : samples)
        {
            const NNumber number = Split(sample, maxExponent);
            used |= number.whole;
            if(GetExponent(sample) == MAX_EXPONENT)
            {
                flags |= HAS_INFINITE;
            }
            else if(number.whole == 0)
            {
                flags |= number.rest != 0 ? quint32{ HAS_ZEROS } : 0;
                flags |= number.rest == 0 && sample < 0 ? quint32{ HAS_ZEROS | HAS_NEGATIVE_ZEROS } : 0;
            }
            else if(number.restBits > 0)
            {
                const quint32 ones = (1U << number.restBits) - 1;
                hasZeroEnd = hasZeroEnd || number.rest == 0;
                hasOneEnd = hasOneEnd || number.rest == ones;
                hasMixedEnd = hasMixedEnd || (number.rest != 0 && number.rest != ones);
            }
        }
        if(hasMixedEnd)
        {
            flags |= HAS_END;
        }
        else if(hasOneEnd)
        {
            flags |= hasZeroEnd ? ENDS_WITH_SAME : ENDS_WITH_ONES;
        }
        const unsigned shift = used == 0 ? 0 : std::min(static_cast<unsigned>(std::countr_zero(used)), MANTISSA_BITS);

        quint32 crc = ALL_ONES;
        NLsbBitWriter bits;
        for(qint32& sample : samples)
        {
            const quint32 mantissa = static_cast<quint32>(sample) & MANTISSA_MASK;
            const quint32 exponent = GetExponent(sample);
            const quint32 sign = sample < 0 ? 1 : 0;
            const NNumber number = Split(sample, maxExponent);
            crc = crc * 27 + mantissa * 9 + exponent * 3 + sign;
            if(exponent == MAX_EXPONENT)
            {
                bits.Write(mantissa != 0 ? 1 : 0, 1);
                bits.Write(mantissa, mantissa != 0 ? MANTISSA_BITS : 0);
            }
            else if(number.whole == 0)
            {
                WriteZero(bits, flags, maxExponent, number.rest != 0, sample);
            }
            else if(number.restBits > 0 && (flags & ENDS_WITH_SAME) != 0)
            {
                bits.Write(number.rest & 1, 1);
            }
            else if(number.restBits > 0 && (flags & HAS_END) != 0)
            {
                bits.Write(number.rest, number.restBits);
            }
            const qint32 whole = static_cast<qint32>(number.whole >> shift);
            sample = sign != 0 ? -whole : whole;
        }
        constexpr quint8 USUAL_EXPONENT = 127; // of the number one
        NByteBuilder parts;
        AddPart(parts, NWavpackBlock::FLOAT_INFO, std::array<quint8, 4>{ static_cast<quint8>(flags), static_cast<quint8>(shift), static_cast<quint8>(maxExponent), USUAL_EXPONENT });
        if((flags & ~quint32{ ENDS_WITH_ONES }) != 0)
        {
            AddPart(parts, NWavpackBlock::MORE_BITS, MakeMoreBits(bits, crc));
        }
        return parts.GetBytes();
    }

private:
    enum NFlag : quint32
    {
        ENDS_WITH_ONES = 1,
        ENDS_WITH_SAME = 2, // a bit says if they are ones
        HAS_END = 4,
        HAS_ZEROS = 8, // zeros that were something else: numbers that are too small for the whole ones, or zeros with a sign
        HAS_NEGATIVE_ZEROS = 16,
        HAS_INFINITE = 32
    };
    struct NNumber
    {
        quint32 whole = 0; // as if all numbers had the largest exponent
        quint32 rest = 0;  // the bits that fall off
        unsigned restBits = 0;
    };

    static constexpr unsigned MANTISSA_BITS = 23;
    static constexpr quint32 HIDDEN_BIT = 1U << MANTISSA_BITS;
    static constexpr quint32 MANTISSA_MASK = HIDDEN_BIT - 1;
    static constexpr quint32 MAX_EXPONENT = 255; // not a number, or without an end

    [[nodiscard]] static quint32 GetExponent(qint32 sample)
    {
        return static_cast<quint32>(sample) >> MANTISSA_BITS & 0xFF;
    }

    [[nodiscard]] static NNumber Split(qint32 sample, quint32 maxExponent)
    {
        const quint32 exponent = GetExponent(sample);
        const quint32 mantissa = static_cast<quint32>(sample) & MANTISSA_MASK;
        NNumber number;
        if(exponent == MAX_EXPONENT)
        {
            number.whole = 2 * HIDDEN_BIT;
        }
        else
        {
            const quint32 value = mantissa | (exponent > 0 ? HIDDEN_BIT : 0);
            number.restBits = std::max(maxExponent, 1U) - std::max(exponent, 1U);
            number.whole = number.restBits > MANTISSA_BITS ? 0 : value >> number.restBits;
            number.rest = number.restBits > MANTISSA_BITS ? value : value & ((1U << number.restBits) - 1);
        }
        return number;
    }

    static void WriteZero(NLsbBitWriter& bits, quint32 flags, quint32 maxExponent, bool isSmall, qint32 sample)
    {
        constexpr quint32 MIN_EXPONENT = 25; // with less, all small numbers have the exponent 0
        const quint32 sign = sample < 0 ? 1 : 0;
        if((flags & HAS_ZEROS) != 0)
        {
            bits.Write(isSmall ? 1 : 0, 1);
            if(isSmall)
            {
                bits.Write(static_cast<quint32>(sample) & MANTISSA_MASK, MANTISSA_BITS);
                bits.Write(GetExponent(sample), maxExponent >= MIN_EXPONENT ? 8 : 0);
                bits.Write(sign, 1);
            }
            else if((flags & HAS_NEGATIVE_ZEROS) != 0)
            {
                bits.Write(sign, 1);
            }
        }
    }
};

}

NWavpackPacker::NWavpackPacker(const NSoundFormat& format, NPackLevel level, quint64 total)
    : format(format)
    , level(level)
    , total(total)
{
    constexpr quint32 RATE_START = 23;
    if(format.isDsd)
    {
        constexpr quint32 MAX_RATE = 48000;
        constexpr unsigned MAX_SPEED = 8;
        for(; this->format.rate > MAX_RATE && this->format.rate % 2 == 0 && this->speed < MAX_SPEED; this->speed++)
        {
            this->format.rate /= 2;
        }
        this->flags |= NWavpackBlock::IS_DSD;
    }
    else
    {
        this->flags |= format.GetSampleSize() - 1;
    }
    this->flags |= format.isFloat ? quint32{ NWavpackBlock::IS_FLOAT } : 0;
    // The last number means that a part of its own has the rate.
    const size_t rate = static_cast<size_t>(std::ranges::find(NWavpackBlock::RATES, this->format.rate) - NWavpackBlock::RATES.begin());
    this->flags |= static_cast<quint32>(rate) << RATE_START;

    // Speakers on the left and on the right share a block.
    static constexpr std::array<std::pair<quint32, quint32>, 6> SIDES{ { { 0, 1 }, { 4, 5 }, { 6, 7 }, { 9, 10 }, { 12, 14 }, { 15, 17 } } };
    std::vector<quint32> speakers;
    for(quint32 bit = 0; bit < 32; bit++)
    {
        if((format.speakers >> bit & 1) != 0)
        {
            speakers.push_back(bit);
        }
    }
    unsigned channel = 0;
    while(channel < format.channels)
    {
        NPair pair{ channel, 1 };
        if(format.channels == 2)
        {
            pair.count = 2;
        }
        else if(channel + 1 < speakers.size() && channel + 1 < format.channels)
        {
            pair.count = std::ranges::find(SIDES, std::pair(speakers[channel], speakers[channel + size_t{ 1 }])) != SIDES.end() ? 2 : 1;
        }
        this->pairs.push_back(pair);
        channel += pair.count;
    }
}

quint32 NWavpackPacker::GetBlockSize() const
{
    constexpr quint32 MIN_SIZE = 8192;
    constexpr quint32 MAX_SIZE = 65536;
    return std::clamp(this->format.rate / 2, MIN_SIZE, MAX_SIZE);
}

std::vector<quint8> NWavpackPacker::Pack(std::span<const qint32> samples, quint64 number) const
{
    std::vector<quint8> packed;
    const size_t count = samples.size() / this->format.channels;
    for(const NPair& pair : this->pairs)
    {
        NSamples part(count * pair.count);
        for(size_t index = 0; index < part.size(); index++)
        {
            part[index] = samples[index / pair.count * this->format.channels + pair.first + index % pair.count];
        }
        const std::vector<quint8> block = PackPair(std::move(part), pair, number * GetBlockSize());
        packed.insert(packed.end(), block.begin(), block.end());
    }
    return packed;
}

std::vector<quint8> NWavpackPacker::PackPair(NSamples samples, const NPair& pair, quint64 start) const
{
    constexpr quint32 SHIFT_START = 13;
    constexpr quint32 WIDTH_START = 18;
    constexpr unsigned MAX_WIDTH = 23; // without the sign
    quint32 blockFlags = this->flags;
    const quint32 count = static_cast<quint32>(samples.size() / pair.count);
    blockFlags |= pair.count == 1 ? quint32{ NWavpackBlock::MONO } : 0;
    blockFlags |= pair.first == 0 ? quint32{ NWavpackBlock::IS_FIRST } : 0;
    blockFlags |= pair.first + pair.count == this->format.channels ? quint32{ NWavpackBlock::IS_LAST } : 0;
    size_t channelCount = pair.count;
    bool isSame = channelCount == 2;
    for(size_t index = 0; index < samples.size() && isSame; index += 2)
    {
        isSame = samples[index] == samples[index + 1];
    }
    if(isSame)
    {
        for(size_t index = 0; index < count; index++)
        {
            samples[index] = samples[index * 2];
        }
        samples.resize(count);
        channelCount = 1;
        blockFlags |= NWavpackBlock::IS_COPIED;
    }

    NByteBuilder parts;
    if(pair.first == 0)
    {
        if(this->format.channels > 2 || this->format.speakers != (this->format.channels == 1 ? 0x4U : 0x3U))
        {
            NByteBuilder speakers;
            speakers.AddU8(static_cast<quint8>(this->format.channels));
            speakers.AddLe(this->format.speakers);
            AddPart(parts, NWavpackBlock::CHANNELS, speakers.GetBytes());
        }
        if(std::ranges::find(NWavpackBlock::RATES, this->format.rate) == NWavpackBlock::RATES.end())
        {
            NByteBuilder rate;
            rate.AddLe(this->format.rate);
            constexpr size_t RATE_SIZE = 3;
            AddPart(parts, NWavpackBlock::RATE, std::span(rate.GetBytes()).first(this->format.rate >> 24 == 0 ? RATE_SIZE : RATE_SIZE + 1));
        }
    }
    quint32 crc = 0;
    if(this->format.isDsd)
    {
        crc = GetCrc(samples);
        AddPart(parts, NWavpackBlock::DSD, NWavpackDsdPacker::Pack(samples, channelCount, static_cast<quint8>(this->speed)));
    }
    else
    {
        const auto merge = [&samples]
        {
            quint32 sizes = 0;
            quint32 used = 0;
            for(const qint32 sample : samples)
            {
                sizes |= GetSize(sample);
                used |= static_cast<quint32>(sample);
            }
            return std::pair(static_cast<unsigned>(std::bit_width(sizes)), used);
        };
        if(this->format.isFloat)
        {
            parts.AddBytes(NFloatCutter::Cut(samples));
        }
        else
        {
            const auto [width, used] = merge();
            const unsigned shift = used == 0 ? 0 : static_cast<unsigned>(std::countr_zero(used));
            if(shift > 0)
            {
                std::ranges::transform(samples, samples.begin(), [shift](qint32 sample)
                                       {
                                           return sample >> shift;
                                       });
                blockFlags |= shift << SHIFT_START;
            }
            if(width > MAX_WIDTH + shift)
            {
                parts.AddBytes(CutLarge(samples, width - shift - MAX_WIDTH));
                blockFlags |= NWavpackBlock::IS_LARGE;
            }
        }
        blockFlags |= merge().first << WIDTH_START;
        crc = GetCrc(samples);
        bool isJoint = false;
        parts.AddBytes(PackBest(samples, channelCount, this->level, isJoint));
        blockFlags |= isJoint ? quint32{ NWavpackBlock::JOINT } : 0;
    }
    std::vector<quint8> block = MakeBlock(blockFlags, crc, start, count, parts.GetBytes());
    return block;
}

std::vector<quint8> NWavpackPacker::MakeBlock(quint32 flags, quint32 crc, quint64 start, quint32 count, std::span<const quint8> parts) const
{
    constexpr quint16 VERSION = 0x407;
    constexpr quint16 DSD_VERSION = 0x410;
    constexpr quint64 TOTAL_UNIT = 0xFFFFFFFF; // the largest number with 32 bits means that the total is not known
    constexpr size_t UNCOUNTED_SIZE = 8;
    NByteBuilder block;
    block.AddBytes(QByteArrayLiteral("wvpk"));
    block.AddLe(static_cast<quint32>(static_cast<size_t>(NWavpackBlock::HEAD_SIZE) - UNCOUNTED_SIZE + parts.size()));
    block.AddLe(this->format.isDsd ? DSD_VERSION : VERSION);
    block.AddU8(static_cast<quint8>(start >> 32));
    block.AddU8(static_cast<quint8>(this->total / TOTAL_UNIT));
    block.AddLe(static_cast<quint32>(this->total % TOTAL_UNIT));
    block.AddLe(static_cast<quint32>(start));
    block.AddLe(count);
    block.AddLe(flags);
    block.AddLe(crc);
    block.AddBytes(parts);
    return block.GetBytes();
}

}
