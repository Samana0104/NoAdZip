#include "NWavpackModel.h"

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

// The numbers may overflow in damaged files.
[[nodiscard]] qint32 Add(qint32 left, qint64 right)
{
    return static_cast<qint32>(static_cast<quint32>(left) + static_cast<quint32>(right));
}

[[nodiscard]] qint64 Weigh(int weight, qint64 sample)
{
    return (weight * sample + 512) >> 10;
}

[[nodiscard]] int RestoreWeight(qint8 stored)
{
    const int weight = stored * 8;
    return weight + (weight > 0 ? (weight + 64) >> 7 : 0);
}

}

qint32 NWavpackPower::Get(int logarithm)
{
    static const std::array<quint32, 256> TABLE = []
    {
        std::array<quint32, 256> table{};
        for(size_t index = 0; index < table.size(); index++)
        {
            table[index] = static_cast<quint32>(std::lround(std::exp2(static_cast<double>(index) / 256) * 256));
        }
        return table;
    }();
    constexpr int WHOLE_SHIFT = 9;
    const int positive = std::abs(logarithm);
    const quint32 value = TABLE[static_cast<size_t>(positive & 0xFF)];
    const int shift = positive >> 8;
    const qint32 power = static_cast<qint32>(shift <= WHOLE_SHIFT ? value >> (WHOLE_SHIFT - shift) : value << ((shift - WHOLE_SHIFT) & 31));
    return logarithm < 0 ? static_cast<qint32>(0U - static_cast<quint32>(power)) : power;
}

int NWavpackPower::GetLogarithm(quint32 value)
{
    static const std::array<quint8, 256> TABLE = []
    {
        std::array<quint8, 256> table{};
        for(size_t index = 0; index < table.size(); index++)
        {
            table[index] = static_cast<quint8>(std::lround(std::log2(1 + static_cast<double>(index) / 256) * 256));
        }
        return table;
    }();
    constexpr int TABLE_BITS = 9;
    value += value >> TABLE_BITS;
    const int size = std::bit_width(value);
    const quint32 index = size < TABLE_BITS ? value << (TABLE_BITS - size) : value >> (size - TABLE_BITS);
    return (size << 8) + TABLE[index & 0xFF];
}

NWavpackPrediction::NWavpackPrediction(int term, int step)
    : term(term)
    , step(step)
{
    const bool isKnown = (term >= FIRST_CROSS && term <= LAST_TERM && term != 0) || term == LINE || term == FLAT_LINE;
    if(!isKnown)
    {
        ThrowDamaged();
    }
}

void NWavpackPrediction::ReadWeights(NByteParser& parser, size_t channelCount)
{
    for(int& weight : std::span(this->weights).first(channelCount))
    {
        weight = RestoreWeight(static_cast<qint8>(parser.ReadU8()));
    }
}

QByteArray NWavpackPrediction::StoreWeights(size_t channelCount)
{
    constexpr int MAX_WEIGHT = 1024;
    QByteArray stored;
    for(int& weight : std::span(this->weights).first(channelCount))
    {
        const int limited = std::clamp(weight, -MAX_WEIGHT, MAX_WEIGHT);
        const qint8 value = static_cast<qint8>((limited - (limited > 0 ? (limited + 64) >> 7 : 0) + 4) >> 3);
        stored.append(static_cast<char>(value));
        weight = RestoreWeight(value);
    }
    return stored;
}

void NWavpackPrediction::ForgetPast()
{
    this->past = {};
}

void NWavpackPrediction::ReadPast(NByteParser& parser, size_t channelCount)
{
    const bool isLine = this->term > LAST_TERM;
    const size_t count = isLine ? 2 : this->term < 0 ? 1
                                                     : static_cast<size_t>(this->term);
    for(size_t number = 0; number < count * channelCount; number++)
    {
        // For lines, the numbers of one channel come together.
        const size_t channel = isLine ? number / count : number % channelCount;
        const size_t index = isLine ? number % count : number / channelCount;
        this->past[channel][index] = NWavpackPower::Get(static_cast<qint16>(parser.ReadLe16()));
    }
}

void NWavpackPrediction::Unpack(std::span<qint32> samples, size_t channelCount)
{
    Process<false>(samples, channelCount);
}

void NWavpackPrediction::Pack(std::span<qint32> samples, size_t channelCount)
{
    Process<true>(samples, channelCount);
}

template <bool IS_PACKING>
void NWavpackPrediction::Process(std::span<qint32> samples, size_t channelCount)
{
    if(this->term > 0)
    {
        for(size_t channel = 0; channel < channelCount; channel++)
        {
            ProcessChannel<IS_PACKING>(samples, channel, channelCount);
        }
    }
    else if(channelCount == 2)
    {
        ProcessCross<IS_PACKING>(samples);
    }
    else
    {
        ThrowDamaged();
    }
}

template <bool IS_PACKING>
void NWavpackPrediction::ProcessChannel(std::span<qint32> samples, size_t channel, size_t channelCount)
{
    std::array<qint32, 8>& recent = this->past[channel];
    int weight = this->weights[channel];
    size_t read = 0;
    size_t write = static_cast<size_t>(this->term) & 7;
    for(size_t index = channel; index < samples.size(); index += channelCount)
    {
        qint64 source = recent[read];
        if(this->term > LAST_TERM)
        {
            const qint64 last = recent[0];
            source = this->term == LINE ? 2 * last - recent[1] : last + ((last - recent[1]) >> 1);
            source = static_cast<qint32>(source);
            recent[1] = recent[0];
        }
        const qint64 predicted = Weigh(weight, source);
        const qint32 number = samples[index];
        const qint32 result = Add(number, IS_PACKING ? -predicted : predicted);
        const qint32 error = IS_PACKING ? result : number;
        const qint32 sample = IS_PACKING ? number : result;
        if(source != 0 && error != 0)
        {
            weight += (source < 0) == (error < 0) ? this->step : -this->step;
        }
        samples[index] = result;
        if(this->term > LAST_TERM)
        {
            recent[0] = sample;
        }
        else
        {
            recent[write] = sample;
            read = (read + 1) & 7;
            write = (write + 1) & 7;
        }
    }
    this->weights[channel] = weight;
}

template <bool IS_PACKING>
qint32 NWavpackPrediction::ConvertCross(qint32& number, qint32 source, size_t channel)
{
    constexpr int MAX_WEIGHT = 1024;
    int& weight = this->weights[channel];
    const qint64 predicted = Weigh(weight, source);
    const qint32 result = Add(number, IS_PACKING ? -predicted : predicted);
    const qint32 error = IS_PACKING ? result : number;
    const qint32 sample = IS_PACKING ? number : result;
    if(source != 0 && error != 0)
    {
        weight = std::clamp(weight + ((source < 0) == (error < 0) ? this->step : -this->step), -MAX_WEIGHT, MAX_WEIGHT);
    }
    number = result;
    return sample;
}

template <bool IS_PACKING>
void NWavpackPrediction::ProcessCross(std::span<qint32> samples)
{
    constexpr int LEFT_FIRST = -1;
    constexpr int RIGHT_FIRST = -2;
    for(size_t index = 0; index + 1 < samples.size(); index += 2)
    {
        qint32& left = samples[index];
        qint32& right = samples[index + 1];
        if(this->term == LEFT_FIRST)
        {
            const qint32 sample = ConvertCross<IS_PACKING>(left, this->past[0][0], 0);
            this->past[0][0] = ConvertCross<IS_PACKING>(right, sample, 1);
        }
        else if(this->term == RIGHT_FIRST)
        {
            const qint32 sample = ConvertCross<IS_PACKING>(right, this->past[1][0], 1);
            this->past[1][0] = ConvertCross<IS_PACKING>(left, sample, 0);
        }
        else
        {
            const qint32 sample = ConvertCross<IS_PACKING>(left, this->past[0][0], 0);
            this->past[0][0] = ConvertCross<IS_PACKING>(right, this->past[1][0], 1);
            this->past[1][0] = sample;
        }
    }
}

}
