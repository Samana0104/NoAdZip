#include "NAlacPacker.h"

#include "NAlacBlock.h"
#include "NByteBuilder.h"
#include "NLinearPrediction.h"
#include "NMsbBitWriter.h"

namespace NoAdZip
{

namespace
{

// The usual settings of the format
constexpr quint32 RICE_HISTORY = 40;
constexpr quint32 RICE_START = 10;
constexpr unsigned RICE_LIMIT = 14;
constexpr unsigned FACTOR_SHIFT = 9;
constexpr unsigned FACTOR_BITS = 16;
constexpr quint32 RICE_FACTOR = 4; // stands for 1

using NValues = std::vector<qint32>;
using NFactors = NLinearPrediction::NFactors;

[[nodiscard]] qint32 Wrap(qint64 value, unsigned size)
{
    const quint32 low = static_cast<quint32>(value);
    return static_cast<qint32>(low << (32 - size)) >> (32 - size);
}

void WriteSigned(NMsbBitWriter& bits, qint32 value, unsigned size)
{
    bits.Write(size == 32 ? static_cast<quint32>(value) : static_cast<quint32>(value) & ((1U << size) - 1), size);
}

// What the adapting prediction gets wrong. NAlacBlock does the opposite.
[[nodiscard]] NValues GetErrors(const NValues& samples, NFactors factors, unsigned sampleBits)
{
    const size_t order = factors.order;
    NValues errors(samples.size());
    for(size_t index = 0; index < std::min(order + 1, samples.size()); index++)
    {
        errors[index] = index == 0 ? samples[0] : Wrap(qint64{ samples[index] } - samples[index - 1], sampleBits);
    }
    const unsigned shift = factors.shift;
    const qint64 rounding = 1LL << (shift - 1);
    for(size_t index = order + 1; index < samples.size(); index++)
    {
        const qint32* const past = samples.data() + index - order;
        const qint64 base = past[-1];
        qint64 sum = 0;
        for(size_t back = 0; back < order; back++)
        {
            sum += (past[order - 1 - back] - base) * factors.values[back];
        }
        qint32 error = Wrap(samples[index] - base - ((sum + rounding) >> shift), sampleBits);
        errors[index] = error;
        const int errorSign = (error > 0) - (error < 0);
        for(size_t back = order; back > 0 && error * qint64{ errorSign } > 0; back--)
        {
            const qint64 distance = base - past[order - back];
            const int sign = ((distance > 0) - (distance < 0)) * errorSign;
            factors.values[back - 1] = static_cast<qint16>(factors.values[back - 1] - sign);
            const qint64 step = (distance * sign >> shift) * static_cast<qint64>(order - back + 1);
            error = static_cast<qint32>(error - step);
        }
    }
    return errors;
}

// Counts bits, or writes them.
class NRiceWriter final
{
public:
    explicit NRiceWriter(NMsbBitWriter* out)
        : out(out)
    {
    }

    // One number, whose usual size is about 2^parameter
    void Write(quint32 value, unsigned parameter, unsigned wholeBits)
    {
        constexpr unsigned MAX_PREFIX = 9;
        const quint32 step = (1U << parameter) - 1;
        const quint32 ones = value / step;
        if(ones >= MAX_PREFIX)
        {
            Put((1U << MAX_PREFIX) - 1, MAX_PREFIX);
            Put(value, wholeBits);
            return;
        }
        Put(((1U << ones) - 1) << 1, ones + 1);
        if(parameter > 1)
        {
            // The smallest rest takes one bit less.
            const quint32 rest = value - ones * step;
            Put(rest == 0 ? 0 : rest + 1, rest == 0 ? parameter - 1 : parameter);
        }
    }

    void WriteErrors(const NValues& errors, unsigned sampleBits)
    {
        constexpr unsigned HISTORY_BITS = 9;
        constexpr quint32 QUIET_LIMIT = 128;
        constexpr quint32 LARGEST = 0xFFFF;
        constexpr unsigned RUN_BITS = 16;
        quint32 history = RICE_START;
        bool isAfterRun = false;
        for(size_t index = 0; index < errors.size(); index++)
        {
            const unsigned parameter = std::min(static_cast<unsigned>(std::bit_width((history >> HISTORY_BITS) + 3)) - 1, RICE_LIMIT);
            const quint32 number = static_cast<quint32>(errors[index]) << 1 ^ static_cast<quint32>(errors[index] >> 31);
            const quint32 stored = number - (isAfterRun ? 1 : 0);
            isAfterRun = false;
            Write(stored, parameter, sampleBits);
            history = stored > LARGEST ? LARGEST : history + number * RICE_HISTORY - (history * RICE_HISTORY >> HISTORY_BITS);
            if(history < QUIET_LIMIT && index + 1 < errors.size())
            {
                constexpr quint32 ROUNDING = 16;
                constexpr unsigned QUIET_BITS = 6;
                const unsigned runParameter = std::min(static_cast<unsigned>(std::countl_zero(history)) - 24 + ((history + ROUNDING) >> QUIET_BITS), RICE_LIMIT);
                quint32 run = 0;
                while(run < LARGEST && index + 1 < errors.size() && errors[index + 1] == 0)
                {
                    run++;
                    index++;
                }
                Write(run, runParameter, RUN_BITS);
                isAfterRun = run < LARGEST;
                history = 0;
            }
        }
    }

    [[nodiscard]] quint64 GetCount() const
    {
        return this->count;
    }

private:
    void Put(quint32 value, unsigned size)
    {
        this->count += size;
        if(this->out)
        {
            this->out->Write(value, size);
        }
    }

    NMsbBitWriter* out;
    quint64 count = 0;
};

struct NPlan
{
    NFactors factors;
    NValues errors;
    quint64 bitCount = 0;
};

[[nodiscard]] NPlan Plan(const NValues& samples, unsigned sampleBits, NPackLevel level)
{
    static constexpr std::array<size_t, 1> FAST_ORDERS{ 4 };
    static constexpr std::array<size_t, 2> NORMAL_ORDERS{ 4, 8 };
    static constexpr std::array<size_t, 5> BEST_ORDERS{ 4, 6, 8, 12, 15 };
    const std::span<const size_t> orders = level == NPackLevel::FAST ? std::span<const size_t>(FAST_ORDERS) : level == NPackLevel::BEST ? std::span<const size_t>(BEST_ORDERS)
                                                                                                                                        : std::span<const size_t>(NORMAL_ORDERS);
    constexpr double SLOPES = 0.5;
    const std::vector<double> window = NLinearPrediction::MakeWindow(samples.size(), SLOPES);
    const NLinearPrediction::NResult result = NLinearPrediction::Analyze(samples, window, orders.back());
    NPlan best;
    best.bitCount = std::numeric_limits<quint64>::max();
    for(const size_t order : orders)
    {
        NPlan plan;
        plan.factors.order = order;
        plan.factors.shift = FACTOR_SHIFT;
        for(size_t index = 0; index < order && order <= result.maxOrder; index++)
        {
            constexpr double LIMIT = 32767;
            plan.factors.values[index] = static_cast<qint32>(std::clamp(std::round(std::ldexp(result.factors[order - 1][index], FACTOR_SHIFT)), -LIMIT, LIMIT));
        }
        plan.errors = GetErrors(samples, plan.factors, sampleBits);
        NRiceWriter counter(nullptr);
        counter.WriteErrors(plan.errors, sampleBits);
        plan.bitCount = counter.GetCount() + order * FACTOR_BITS;
        if(plan.bitCount < best.bitCount)
        {
            best = std::move(plan);
        }
    }
    return best;
}

// How much one channel takes from the other one
struct NMix
{
    qint32 factor = 0;
    unsigned shift = 0;
};

void Mix(NValues& first, NValues& second, const NMix& mix)
{
    for(size_t index = 0; index < first.size() && mix.factor != 0; index++)
    {
        const qint32 side = first[index] - second[index];
        first[index] = second[index] + static_cast<qint32>((qint64{ side } * mix.factor) >> mix.shift);
        second[index] = side;
    }
}

// Looks for the mixture that is the easiest to predict.
[[nodiscard]] NMix ChooseMix(const NValues& first, const NValues& second)
{
    constexpr unsigned SHIFT = 2;
    constexpr qint32 LAST_FACTOR = 4;
    const auto measure = [](const NValues& samples)
    {
        double sum = 0;
        for(size_t index = 2; index < samples.size(); index++)
        {
            sum += static_cast<double>(std::abs(qint64{ samples[index] } - 2 * qint64{ samples[index - 1] } + samples[index - 2]));
        }
        return std::log2(sum + 1);
    };
    NMix best;
    double smallest = measure(first) + measure(second);
    for(qint32 factor = 1; factor <= LAST_FACTOR; factor++)
    {
        const NMix mix{ factor, SHIFT };
        NValues left = first;
        NValues right = second;
        Mix(left, right, mix);
        const double size = measure(left) + measure(right);
        if(size < smallest)
        {
            smallest = size;
            best = mix;
        }
    }
    return best;
}

// One channel, or two that depend on each other
void WriteElement(NMsbBitWriter& out, std::span<NValues> channels, unsigned number, unsigned bits, NPackLevel level)
{
    constexpr unsigned UNUSED_BITS = 12;
    constexpr unsigned PREDICTED_BITS = 16; // The bits below these are not predicted.
    constexpr size_t MIN_COUNT = 32;
    const size_t count = channels[0].size();
    const unsigned lowBits = bits - PREDICTED_BITS;
    const unsigned sampleBits = PREDICTED_BITS + (channels.size() == 2 ? 1 : 0);
    const quint64 plainBits = quint64{ bits } * count * channels.size();
    const std::vector<NValues> original(channels.begin(), channels.end());
    std::vector<NPlan> plans;
    NMix mix;
    quint64 packedBits = 16 + quint64{ lowBits } * count * channels.size();
    if(count >= MIN_COUNT)
    {
        for(NValues& values : channels)
        {
            for(qint32& value : values)
            {
                value >>= lowBits;
            }
        }
        if(channels.size() == 2)
        {
            mix = ChooseMix(channels[0], channels[1]);
            Mix(channels[0], channels[1], mix);
        }
        for(const NValues& values : channels)
        {
            constexpr quint64 SETUP_BITS = 16;
            plans.push_back(Plan(values, sampleBits, level));
            packedBits += plans.back().bitCount + SETUP_BITS;
        }
    }
    const bool isPlain = plans.empty() || packedBits >= plainBits;
    const bool isShort = count != NAlacPacker::BLOCK_SIZE;
    out.Write(channels.size() == 2 ? 1 : 0, 3);
    out.Write(number, 4);
    out.Write(0, UNUSED_BITS);
    out.Write(isShort ? 1 : 0, 1);
    out.Write(isPlain ? 0 : lowBits / 8, 2);
    out.Write(isPlain ? 1 : 0, 1);
    if(isShort)
    {
        out.Write(static_cast<quint32>(count), 32);
    }
    if(isPlain)
    {
        for(size_t index = 0; index < count; index++)
        {
            for(const NValues& values : original)
            {
                WriteSigned(out, values[index], bits);
            }
        }
        return;
    }
    out.Write(mix.shift, 8);
    WriteSigned(out, mix.factor, 8);
    for(const NPlan& plan : plans)
    {
        out.Write(0, 4); // one prediction, not two
        out.Write(plan.factors.shift, 4);
        out.Write(RICE_FACTOR, 3);
        out.Write(static_cast<quint32>(plan.factors.order), 5);
        for(const qint32 factor : std::span(plan.factors.values).first(plan.factors.order))
        {
            WriteSigned(out, factor, FACTOR_BITS);
        }
    }
    for(size_t index = 0; index < count && lowBits > 0; index++)
    {
        for(const NValues& values : original)
        {
            WriteSigned(out, values[index], lowBits);
        }
    }
    for(const NPlan& plan : plans)
    {
        NRiceWriter(&out).WriteErrors(plan.errors, sampleBits);
    }
}

}

NAlacPacker::NAlacPacker(const NSoundFormat& format, NPackLevel level)
    : format(format)
    , level(level)
    , bits(std::max(16U, format.GetSampleSize() * 8))
{
}

unsigned NAlacPacker::GetBits() const
{
    return this->bits;
}

std::vector<quint8> NAlacPacker::Pack(std::span<const qint32> samples) const
{
    constexpr quint32 END = 7;
    const size_t channelCount = this->format.channels;
    const size_t count = samples.size() / channelCount;
    const unsigned shift = this->bits - this->format.GetSampleSize() * 8;
    const std::span<const quint8> order = NAlacBlock::GetOrder(this->format.channels);
    std::vector<NValues> channels(channelCount, NValues(count));
    for(size_t channel = 0; channel < channelCount; channel++)
    {
        for(size_t index = 0; index < count; index++)
        {
            channels[channel][index] = samples[index * channelCount + order[channel]] * (1 << shift);
        }
    }
    NMsbBitWriter out;
    unsigned singles = 0;
    unsigned pairs = 0;
    for(size_t channel = 0; channel < channelCount;)
    {
        // The center comes first, then the pairs, and what is left. Two channels are a pair.
        const bool isPair = channelCount == 2 || (channel > 0 && channel + 1 < channelCount && !(channelCount == 7 && channel == 5));
        const size_t width = isPair ? 2 : 1;
        WriteElement(out, std::span(channels).subspan(channel, width), isPair ? pairs++ : singles++, this->bits, this->level);
        channel += width;
    }
    out.Write(END, 3);
    out.Align();
    std::vector<quint8> packed = out.TakeBytes();
    return packed;
}

QByteArray NAlacPacker::MakeConfig() const
{
    // The names of Apple for the order of the channels
    static constexpr std::array<quint32, MAX_CHANNELS> LAYOUTS{ 100, 101, 113, 116, 120, 124, 142, 127 };
    constexpr quint16 MAX_RUN = 255;
    NByteBuilder config;
    config.AddBe(BLOCK_SIZE);
    config.AddU8(0); // version
    config.AddU8(static_cast<quint8>(this->bits));
    config.AddU8(static_cast<quint8>(RICE_HISTORY));
    config.AddU8(static_cast<quint8>(RICE_START));
    config.AddU8(static_cast<quint8>(RICE_LIMIT));
    config.AddU8(static_cast<quint8>(this->format.channels));
    config.AddBe(MAX_RUN);
    config.AddBe(quint32{ 0 }); // largest packet, not known
    config.AddBe(quint32{ 0 }); // bit rate, not known
    config.AddBe(this->format.rate);
    if(this->format.channels > 2)
    {
        constexpr quint32 LAYOUT_SIZE = 24;
        config.AddBe(LAYOUT_SIZE);
        config.AddBytes(QByteArrayLiteral("chan"));
        config.AddBe(quint32{ 0 });
        config.AddBe(LAYOUTS[this->format.channels - 1] << 16 | this->format.channels);
        config.AddBe(quint64{ 0 });
    }
    return QByteArray(reinterpret_cast<const char*>(config.GetBytes().data()), static_cast<qsizetype>(config.GetBytes().size()));
}

}
