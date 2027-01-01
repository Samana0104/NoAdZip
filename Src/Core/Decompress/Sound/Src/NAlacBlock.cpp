#include "NAlacBlock.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NMemorySource.h"
#include "NMsbBitReader.h"

namespace NoAdZip
{

namespace
{

constexpr unsigned MAX_CHANNELS = 8;
constexpr unsigned HISTORY_BITS = 9; // of the numbers that describe how large the next values are
constexpr unsigned MAX_PREFIX = 9;   // ones in front of a value that does not follow the usual form
constexpr size_t MAX_ORDER = 32;

using NValues = std::vector<qint32>;

[[nodiscard]] qint32 ReadSigned(NMsbBitReader& bits, unsigned size)
{
    const quint32 value = bits.Read(size);
    return static_cast<qint32>(value << (32 - size)) >> (32 - size);
}

// One number, whose usual size is about 2^parameter
[[nodiscard]] quint32 ReadRice(NMsbBitReader& bits, unsigned parameter, unsigned wholeBits)
{
    bits.Fill();
    const unsigned ones = std::min(static_cast<unsigned>(std::countl_one(bits.GetBits())), MAX_PREFIX);
    if(ones == MAX_PREFIX)
    {
        bits.Drop(MAX_PREFIX);
        return bits.Read(wholeBits);
    }
    bits.Drop(ones + 1);
    quint32 value = ones;
    if(parameter > 1)
    {
        // The two smallest endings are one value, which takes one bit less.
        value = (ones << parameter) - ones;
        const quint32 rest = bits.Peek(parameter);
        if(rest > 1)
        {
            value += rest - 1;
            bits.Drop(parameter);
        }
        else
        {
            bits.Drop(parameter - 1);
        }
    }
    return value;
}

void ReadResidual(NMsbBitReader& bits, NValues& values, const NAlacBlock::NConfig& config, quint32 factor, unsigned wholeBits)
{
    constexpr quint32 QUIET_LIMIT = 128;
    constexpr quint32 LARGEST = 0xFFFF;
    constexpr unsigned RUN_BITS = 16;
    const auto getParameter = [](quint32 number)
    {
        return 31U - static_cast<unsigned>(std::countl_zero(number));
    };
    quint32 history = config.riceStart;
    bool isAfterRun = false;
    for(size_t index = 0; index < values.size(); index++)
    {
        const unsigned parameter = std::min(getParameter((history >> HISTORY_BITS) + 3), config.riceLimit);
        const quint32 stored = ReadRice(bits, parameter, wholeBits);
        const quint32 number = stored + (isAfterRun ? 1 : 0); // a zero would have been part of the run
        isAfterRun = false;
        values[index] = static_cast<qint32>(number >> 1) ^ -static_cast<qint32>(number & 1);
        history = stored > LARGEST ? LARGEST : history + number * factor - (history * factor >> HISTORY_BITS);
        if(history < QUIET_LIMIT && index + 1 < values.size())
        {
            // Zeros follow. Their number is packed in the same way.
            constexpr quint32 ROUNDING = 16;
            constexpr unsigned QUIET_BITS = 6;
            const unsigned runParameter = std::min(static_cast<unsigned>(std::countl_zero(history)) - 24 + ((history + ROUNDING) >> QUIET_BITS), config.riceLimit);
            const quint32 run = ReadRice(bits, runParameter, RUN_BITS);
            if(run > values.size() - index - 1)
            {
                ThrowDamaged();
            }
            std::fill_n(values.begin() + static_cast<ptrdiff_t>(index + 1), run, 0);
            index += run;
            isAfterRun = run < LARGEST;
            history = 0;
        }
        constexpr size_t CHECK_STEP = 256;
        if(index % CHECK_STEP == 0)
        {
            bits.CheckEnd();
        }
    }
    bits.CheckEnd();
}

[[nodiscard]] qint32 Wrap(qint64 value, unsigned size)
{
    const quint32 low = static_cast<quint32>(value);
    return static_cast<qint32>(low << (32 - size)) >> (32 - size);
}

// Turns the errors of the prediction into samples. The factors adapt to the sound.
void Predict(NValues& values, std::array<qint16, MAX_ORDER>& factors, size_t order, unsigned shift, unsigned sampleBits)
{
    constexpr size_t SIMPLE_ORDER = 31; // only the difference to the last sample
    if(values.empty() || order == 0)
    {
        return;
    }
    const size_t startCount = order == SIMPLE_ORDER ? values.size() : std::min(order + 1, values.size());
    for(size_t index = 1; index < startCount; index++)
    {
        values[index] = Wrap(qint64{ values[index - 1] } + values[index], sampleBits);
    }
    const qint64 rounding = shift == 0 ? 0 : 1LL << (shift - 1);
    for(size_t index = startCount; index < values.size(); index++)
    {
        const qint32* const past = values.data() + index - order;
        const qint64 base = past[-1];
        qint32 error = values[index];
        qint64 sum = 0;
        for(size_t back = 0; back < order; back++)
        {
            sum += (past[order - 1 - back] - base) * factors[back];
        }
        const int errorSign = (error > 0) - (error < 0);
        values[index] = Wrap(base + ((sum + rounding) >> shift) + error, sampleBits);
        // Moves the factors a little into the direction that makes the error smaller.
        for(size_t back = order; back > 0 && error * qint64{ errorSign } > 0; back--)
        {
            const qint64 distance = base - past[order - back];
            const int sign = ((distance > 0) - (distance < 0)) * errorSign;
            factors[back - 1] = static_cast<qint16>(factors[back - 1] - sign);
            const qint64 step = (distance * sign >> shift) * static_cast<qint64>(order - back + 1);
            error = static_cast<qint32>(error - step);
        }
    }
}

// One channel, or two that depend on each other
void ReadElement(NMsbBitReader& bits, const NAlacBlock::NConfig& config, std::span<NValues> channels)
{
    constexpr unsigned UNUSED_BITS = 12;
    constexpr quint32 DEFAULT_FACTOR = 4; // the factor in the config has this unit
    static_cast<void>(bits.Read(4));      // the number of this element
    static_cast<void>(bits.Read(UNUSED_BITS));
    const bool hasCount = bits.Read(1) != 0;
    const unsigned lowBits = bits.Read(2) * 8; // stored without a prediction
    const bool isPlain = bits.Read(1) != 0;
    const quint32 count = hasCount ? bits.Read(32) : config.frameCount;
    if(count > config.frameCount || lowBits >= config.bits)
    {
        ThrowDamaged();
    }
    for(NValues& values : channels)
    {
        values.resize(count);
    }
    if(isPlain)
    {
        for(quint32 index = 0; index < count; index++)
        {
            for(NValues& values : channels)
            {
                values[index] = ReadSigned(bits, config.bits);
            }
        }
        bits.CheckEnd();
        return;
    }

    struct NPrediction
    {
        quint32 kind = 0;
        unsigned shift = 0;
        quint32 riceFactor = 0;
        size_t order = 0;
        std::array<qint16, MAX_ORDER> factors{};
    };
    const unsigned sampleBits = config.bits - lowBits + (channels.size() == 2 ? 1 : 0); // the difference needs one more
    constexpr unsigned MAX_SAMPLE_BITS = 32;
    const unsigned mixShift = bits.Read(8);
    const qint64 mixFactor = static_cast<qint8>(bits.Read(8));
    if(sampleBits > MAX_SAMPLE_BITS || mixShift >= MAX_SAMPLE_BITS)
    {
        ThrowDamaged();
    }
    std::array<NPrediction, 2> predictions;
    for(NPrediction& prediction : std::span(predictions).first(channels.size()))
    {
        prediction.kind = bits.Read(4);
        prediction.shift = bits.Read(4);
        prediction.riceFactor = bits.Read(3);
        prediction.order = bits.Read(5);
        for(size_t index = 0; index < prediction.order; index++)
        {
            prediction.factors[index] = static_cast<qint16>(bits.Read(16));
        }
    }
    std::vector<quint32> low(lowBits == 0 ? 0 : count * channels.size());
    for(quint32& value : low)
    {
        value = bits.Read(lowBits);
    }
    for(size_t channel = 0; channel < channels.size(); channel++)
    {
        constexpr size_t FIRST_PASS_ORDER = 31;
        NPrediction& prediction = predictions[channel];
        ReadResidual(bits, channels[channel], config, prediction.riceFactor * config.riceHistory / DEFAULT_FACTOR, sampleBits);
        if(prediction.kind != 0)
        {
            std::array<qint16, MAX_ORDER> none{};
            Predict(channels[channel], none, FIRST_PASS_ORDER, 0, sampleBits);
        }
        Predict(channels[channel], prediction.factors, prediction.order, prediction.shift, sampleBits);
    }
    if(channels.size() == 2 && mixFactor != 0)
    {
        for(quint32 index = 0; index < count; index++)
        {
            const qint64 middle = channels[0][index];
            const qint64 side = channels[1][index];
            const qint64 right = middle - ((side * mixFactor) >> mixShift);
            channels[1][index] = static_cast<qint32>(right);
            channels[0][index] = static_cast<qint32>(right + side);
        }
    }
    for(size_t index = 0; index < low.size(); index++)
    {
        qint32& value = channels[index % channels.size()][index / channels.size()];
        value = static_cast<qint32>(static_cast<quint32>(value) << lowBits | low[index]);
    }
}

}

NAlacBlock::NConfig NAlacBlock::ReadConfig(QByteArrayView data)
{
    constexpr qsizetype SIZE = 24;
    constexpr quint32 MAX_FRAME_COUNT = 1024 * 1024;
    // Old files put the settings into two more boxes.
    if(data.size() >= 12 && data.sliced(4).startsWith("frma"))
    {
        data = data.sliced(12);
    }
    if(data.size() >= 12 && data.sliced(4).startsWith("alac"))
    {
        data = data.sliced(12);
    }
    if(data.size() < SIZE)
    {
        ThrowDamaged();
    }
    const auto readU8 = [data](qsizetype pos)
    {
        return static_cast<quint8>(data.at(pos));
    };
    NConfig config;
    config.frameCount = qFromBigEndian<quint32>(data.data());
    config.bits = readU8(5);
    config.riceHistory = readU8(6);
    config.riceStart = readU8(7);
    config.riceLimit = readU8(8);
    config.channels = readU8(9);
    config.rate = qFromBigEndian<quint32>(data.data() + 20);
    const bool isKnownSize = config.bits == 16 || config.bits == 20 || config.bits == 24 || config.bits == 32;
    if(!isKnownSize || config.channels == 0 || config.channels > MAX_CHANNELS || config.frameCount == 0 || config.frameCount > MAX_FRAME_COUNT || config.riceLimit == 0 || config.riceLimit > 16)
    {
        ThrowDamaged();
    }
    return config;
}

std::span<const quint8> NAlacBlock::GetOrder(unsigned channels)
{
    // For each number of channels: where a channel of the packet goes
    static constexpr std::array<std::array<quint8, MAX_CHANNELS>, MAX_CHANNELS> ORDERS{ { { 0 }, { 0, 1 }, { 2, 0, 1 }, { 2, 0, 1, 3 }, { 2, 0, 1, 3, 4 }, { 2, 0, 1, 4, 5, 3 }, { 2, 0, 1, 4, 5, 6, 3 }, { 2, 6, 7, 0, 1, 4, 5, 3 } } };
    return std::span(ORDERS[channels - 1]).first(channels);
}

void NAlacBlock::Unpack(const QByteArray& packet, const NConfig& config, NSampleSource::NSamples& out)
{
    enum NElement
    {
        SINGLE = 0,
        PAIR = 1,
        LOW_SOUND = 3,
        DATA = 4,
        FILL = 6,
        END = 7
    };
    const NInputPtr input = MakeInput(std::make_unique<NMemorySource>(packet));
    NMsbBitReader bits(*input);
    std::array<NValues, MAX_CHANNELS> channels;
    size_t done = 0;
    while(done < config.channels)
    {
        const quint32 kind = bits.Read(3);
        const size_t width = kind == PAIR ? 2 : 1;
        if((kind == SINGLE || kind == LOW_SOUND || kind == PAIR) && done + width <= config.channels)
        {
            ReadElement(bits, config, std::span(channels).subspan(done, width));
            done += width;
        }
        else if(kind == FILL)
        {
            constexpr quint32 LONG = 15;
            const quint32 size = bits.Read(4);
            const quint32 bytes = size == LONG ? size + bits.Read(8) - 1 : size;
            for(quint32 index = 0; index < bytes; index++)
            {
                static_cast<void>(bits.Read(8));
            }
            bits.CheckEnd();
        }
        else
        {
            ThrowDamaged();
        }
    }
    const std::span<const quint8> order = GetOrder(config.channels);
    const size_t count = channels[0].size();
    const size_t start = out.size();
    out.resize(start + count * config.channels);
    for(size_t channel = 0; channel < config.channels; channel++)
    {
        if(channels[channel].size() != count)
        {
            ThrowDamaged();
        }
        const size_t place = order[channel];
        for(size_t index = 0; index < count; index++)
        {
            out[start + index * config.channels + place] = channels[channel][index];
        }
    }
}

}
