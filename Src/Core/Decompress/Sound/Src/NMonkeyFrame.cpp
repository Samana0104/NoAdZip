#include "NMonkeyFrame.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NCrc32.h"
#include "NFuzzMode.h"
#include "NMonkeyFilters.h"
#include "NMonkeyNumbers.h"

namespace NoAdZip
{

namespace
{

constexpr int FAST = 1000;
constexpr int HIGH = 3000;
constexpr int EXTRA_HIGH = 4000;
constexpr size_t MAX_CHANNELS = 2;

// The sums for samples of 24 bits can need more than 32 bits. Different versions of the program cut different sums to 32 bits,
// and the files do not say which.
struct NWidth
{
    bool hasWideRounding = false; // in the long filters
    bool hasWideEnd = false;      // in the last step
};

using NNumbers = std::vector<qint32>;

// The numbers of damaged files overflow, which is only defined for numbers without a sign.
[[nodiscard]] qint32 Add(qint32 left, qint32 right)
{
    return static_cast<qint32>(static_cast<quint32>(left) + static_cast<quint32>(right));
}

[[nodiscard]] qint32 Subtract(qint32 left, qint32 right)
{
    return static_cast<qint32>(static_cast<quint32>(left) - static_cast<quint32>(right));
}

[[nodiscard]] qint32 Multiply(qint32 left, qint32 right)
{
    return static_cast<qint32>(static_cast<quint32>(left) * static_cast<quint32>(right));
}

// A bit less than the number, 31/32 of it
[[nodiscard]] qint32 Lessen(qint32 number)
{
    return Multiply(number, 31) >> 5;
}

// Zero counts as positive.
[[nodiscard]] int GetSide(qint64 number)
{
    return number < 0 ? -1 : 1;
}

// The last step of version 3.93
class NMiddleFilter final
{
public:
    [[nodiscard]] qint32 Process(qint32 number)
    {
        std::array<qint32, 4> parts{ this->past[0] };
        for(size_t index = 1; index < parts.size(); index++)
        {
            parts[index] = Subtract(this->past[index - 1], this->past[index]);
        }
        qint32 sum = 0;
        for(size_t index = 0; index < parts.size(); index++)
        {
            sum = Add(sum, Multiply(parts[index], this->factors[index]));
            this->factors[index] += GetSide(parts[index]) * NMonkeySign::Get(number);
        }
        const qint32 sample = Add(number, sum >> 9);
        std::shift_right(this->past.begin(), this->past.end(), 1);
        this->past[0] = sample;
        this->result = Add(sample, Lessen(this->result));
        return this->result;
    }

private:
    std::array<qint32, 4> past{};
    std::array<qint32, 4> factors{ 360, 317, -109, 98 };
    qint32 result = 0;
};

// The last step of the oldest versions
class NOldFilter final
{
public:
    NOldFilter(bool isFast, size_t start, int shift)
        : isFast(isFast)
        , start(start)
        , shift(shift)
    {
    }

    [[nodiscard]] qint32 Process(qint32 number)
    {
        const qint32 processed = this->isFast ? ProcessFast(number) : ProcessSlow(number);
        this->index++;
        return processed;
    }

private:
    [[nodiscard]] qint32 ProcessFast(qint32 number)
    {
        constexpr size_t FAST_START = 3;
        qint32 sample = number;
        if(this->index >= FAST_START)
        {
            const qint32 predicted = Subtract(Multiply(this->past[0], 2), this->past[1]);
            sample = Add(number, Multiply(predicted, this->fastFactor) >> 9);
            this->fastFactor += (number ^ predicted) > 0 ? 1 : -1;
            this->result = Add(this->result, sample);
        }
        else
        {
            this->result = number;
        }
        this->past[1] = this->past[0];
        this->past[0] = sample;
        return this->result;
    }

    [[nodiscard]] qint32 ProcessSlow(qint32 number)
    {
        qint32 sample = number;
        qint32 second = number;
        if(this->index >= this->start)
        {
            const std::array<qint32, 3> parts{ Add(this->past[0], Multiply(Subtract(this->past[2], this->past[1]), 8)), Multiply(Subtract(this->past[0], this->past[1]), 2), this->past[0] };
            static constexpr std::array<int, 3> SPEEDS{ 1, 4, 4 };
            qint32 sum = 0;
            for(size_t place = 0; place < parts.size(); place++)
            {
                sum = Add(sum, Multiply(parts[place], this->factors[place]));
                this->factors[place] += GetSide(parts[place]) * SPEEDS[place] * NMonkeySign::Get(number);
            }
            const qint32 line = Subtract(Multiply(this->pastSecond[0], 2), this->pastSecond[1]);
            const qint32 level = this->pastSecond[0];
            const qint32 secondSum = Subtract(Multiply(line, this->lineFactor), Multiply(level, this->levelFactor));
            sample = Add(number, sum >> 11);
            this->lineFactor += GetSide(line) * 2 * NMonkeySign::Get(sample);
            this->levelFactor -= GetSide(level) * NMonkeySign::Get(sample);
            second = Add(sample, secondSum >> this->shift);
            this->result = Add(second, Lessen(this->result));
        }
        else
        {
            this->result = Add(number, this->result);
        }
        std::shift_right(this->past.begin(), this->past.end(), 1);
        this->past[0] = sample;
        this->pastSecond[1] = this->pastSecond[0];
        this->pastSecond[0] = second;
        return this->result;
    }

    bool isFast;
    size_t start; // the first samples are stored without this filter
    int shift;
    size_t index = 0;
    std::array<qint32, 3> past{};
    std::array<qint32, 2> pastSecond{};
    std::array<qint32, 3> factors{ 64, 115, 64 };
    qint32 lineFactor = 740;
    qint32 levelFactor = 0;
    qint32 fastFactor = 375;
    qint32 result = 0;
};

// The long filter of the oldest versions. skipped: samples at the start that only fill it
void ProcessOldLong(std::span<qint32> numbers, size_t order, int shift)
{
    if(order >= numbers.size())
    {
        return;
    }
    std::vector<qint32> factors(order);
    for(size_t index = order; index < numbers.size(); index++)
    {
        const std::span<const qint32> past = numbers.subspan(index - order, order);
        const int sign = NMonkeySign::Get(numbers[index]);
        quint32 sum = 0;
        for(size_t place = 0; place < order; place++)
        {
            sum += static_cast<quint32>(past[place]) * static_cast<quint32>(factors[place]);
            factors[place] -= GetSide(past[place]) * sign;
        }
        numbers[index] = Subtract(numbers[index], static_cast<qint32>(sum) >> shift);
    }
}

// An extra filter that looks at its input instead of its output
void ProcessOldShort(std::span<qint32> numbers)
{
    std::array<qint32, 8> past{};
    std::array<qint32, 8> factors{};
    for(qint32& number : numbers)
    {
        const int sign = NMonkeySign::Get(number);
        qint32 sum = 0;
        for(size_t place = 0; place < past.size(); place++)
        {
            sum = Add(sum, Multiply(past[place], factors[place]));
            factors[place] -= GetSide(past[place]) * sign;
        }
        std::shift_right(past.begin(), past.end(), 1);
        past[0] = number;
        number = Subtract(number, sum >> 9);
    }
}

void PredictOld(std::span<NNumbers> channels, const NMonkeyFrame::NSettings& settings)
{
    constexpr int SHORT_VERSION = 3830;
    size_t start = 4;
    int shift = 10;
    if(settings.level == HIGH)
    {
        start = 16;
        for(NNumbers& numbers : channels)
        {
            ProcessOldLong(numbers, start, 9);
        }
    }
    else if(settings.level == EXTRA_HIGH)
    {
        const bool hasShort = settings.version >= SHORT_VERSION;
        start = hasShort ? 256 : 128;
        shift = hasShort ? 11 : 10;
        for(NNumbers& numbers : channels)
        {
            if(hasShort)
            {
                ProcessOldShort(std::span(numbers).subspan(std::min(start, numbers.size())));
            }
            ProcessOldLong(numbers, start, hasShort ? 12 : 11);
        }
    }
    std::vector<NOldFilter> filters(channels.size(), NOldFilter(settings.level == FAST, start, shift));
    for(size_t channel = 0; channel < channels.size(); channel++)
    {
        for(qint32& number : channels[channel])
        {
            number = filters[channel].Process(number);
        }
    }
    if(channels.size() == MAX_CHANNELS)
    {
        std::swap(channels[0], channels[1]);
    }
}

void PredictNew(std::span<NNumbers> channels, const NMonkeyFrame::NSettings& settings, const NWidth& width)
{
    constexpr int CROSS_VERSION = 3950;
    constexpr int STEP_VERSION = 3980;
    for(NNumbers& numbers : channels)
    {
        for(const NMonkeyLongFilter::NSettings& filter : NMonkeyLongFilter::GetSettings(settings.level))
        {
            NMonkeyLongFilter(filter, settings.version >= STEP_VERSION, width.hasWideRounding).Unpack(numbers);
        }
    }
    if(settings.version < CROSS_VERSION)
    {
        for(NNumbers& numbers : channels)
        {
            NMiddleFilter filter;
            for(qint32& number : numbers)
            {
                number = filter.Process(number);
            }
        }
        if(channels.size() == MAX_CHANNELS)
        {
            std::swap(channels[0], channels[1]);
        }
        return;
    }
    std::array<NMonkeyLastFilter, MAX_CHANNELS> filters{ NMonkeyLastFilter(width.hasWideEnd), NMonkeyLastFilter(width.hasWideEnd) };
    for(size_t index = 0; index < channels.front().size(); index++)
    {
        for(size_t channel = 0; channel < channels.size(); channel++)
        {
            const std::optional<qint64> other = channels.size() == 1 ? std::nullopt : std::optional(filters[1 - channel].GetResult());
            channels[channel][index] = static_cast<qint32>(filters[channel].Unpack(channels[channel][index], other));
        }
    }
}

}

void NMonkeyFrame::Unpack(QByteArray packed, size_t skippedBits, const NSettings& settings, size_t count, NSampleSource::NSamples& out)
{
    constexpr int NEW_VERSION = 3930;
    constexpr int CRC_VERSION = 3900;
    constexpr int WIDE_VERSION = 3950;
    constexpr unsigned WIDE_BITS = 24;
    constexpr quint32 IS_SILENT = 1;
    constexpr quint32 IS_SAME = 4; // both channels
    constexpr quint32 SILENT_STEREO = 3;
    for(qsizetype pos = 0; pos + 4 <= packed.size(); pos += 4)
    {
        qToBigEndian(qFromLittleEndian<quint32>(packed.constData() + pos), packed.data() + pos);
    }
    const unsigned channelCount = settings.format.channels;
    NMonkeyNumbers reader(std::move(packed), skippedBits, settings.version);
    const quint32 flags = reader.GetFlags();
    const bool isSingle = channelCount == 1 || (flags & IS_SAME) != 0;
    const quint32 silence = channelCount == 1 ? IS_SILENT : SILENT_STEREO;
    std::vector<NNumbers> numbers(isSingle ? 1 : MAX_CHANNELS, NNumbers(count));
    const bool isSilent = (flags & silence) == silence;
    if(!isSilent)
    {
        reader.Read(numbers);
    }
    const size_t start = out.size();
    static constexpr std::array WIDTHS{ NWidth{ false, false }, NWidth{ true, false }, NWidth{ false, true }, NWidth{ true, true } };
    const bool canBeWide = settings.format.bits >= WIDE_BITS && settings.version >= WIDE_VERSION && !IS_FUZZING;
    const std::span<const NWidth> widths = std::span(WIDTHS).first(canBeWide ? WIDTHS.size() : 1);
    bool isRight = false;
    for(size_t attempt = 0; attempt < widths.size() && !isRight; attempt++)
    {
        std::vector<NNumbers> channels = attempt + 1 < widths.size() ? numbers : std::move(numbers);
        if(!isSilent && settings.version >= NEW_VERSION)
        {
            PredictNew(channels, settings, widths[attempt]);
        }
        else if(!isSilent)
        {
            PredictOld(channels, settings);
        }
        out.resize(start + count * channelCount);
        for(size_t index = 0; index < count; index++)
        {
            qint32 left = channels.front()[index];
            qint32 right = left;
            if(!isSingle)
            {
                left = Subtract(channels[1][index], channels[0][index] / 2);
                right = Add(left, channels[0][index]);
            }
            out[start + index * channelCount] = left;
            out[start + (index + 1) * channelCount - 1] = right;
        }
        std::vector<quint8> bytes;
        NSampleSource::Store(std::span(out).subspan(start), settings.format, bytes);
        const quint32 crc = NCrc32::Update(0, bytes.data(), bytes.size()) >> 1;
        isRight = crc == reader.GetCrc() || settings.version < CRC_VERSION || IS_FUZZING;
    }
    if(!isRight)
    {
        throw NArchiveError(NArchiveErrorKind::CHECKSUM);
    }
}

}
