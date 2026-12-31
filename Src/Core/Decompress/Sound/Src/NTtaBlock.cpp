#include "NTtaBlock.h"

#include "NArchiveError.h"
#include "NLsbBitReader.h"
#include "NMemorySource.h"

namespace NoAdZip
{

namespace
{

// Guesses how many bits the next number needs, from the size of the last ones.
class NSizeGuess final
{
public:
    [[nodiscard]] unsigned GetBits() const
    {
        return this->bits;
    }

    void Update(quint32 value)
    {
        constexpr unsigned SPEED = 4;
        constexpr unsigned MAX_BITS = 27; // larger sums would not fit
        this->sum += value - (this->sum >> SPEED);
        if(this->bits > 0 && this->sum < 1U << (this->bits + SPEED))
        {
            this->bits--;
        }
        else if(this->bits < MAX_BITS && this->sum > 1U << (this->bits + SPEED + 1))
        {
            this->bits++;
        }
    }

private:
    static constexpr unsigned START_BITS = 10;

    unsigned bits = START_BITS;
    quint32 sum = 1U << (START_BITS + 4);
};

// Predicts a sample from the ones before it. The factors adapt to the sound.
class NAdaptiveFilter final
{
public:
    NAdaptiveFilter(unsigned sampleSize, const NTtaBlock::NKey& key)
        : shift(sampleSize == 2 ? 9 : sampleSize == 4 ? 12
                                                      : 10)
    {
        std::ranges::copy(key, this->factors.begin());
    }

    // Takes the error of the prediction and returns the sample.
    [[nodiscard]] qint32 Process(qint32 error)
    {
        const quint32 direction = static_cast<quint32>((this->lastError > 0) - (this->lastError < 0));
        quint32 sum = 1U << (this->shift - 1);
        for(size_t index = 0; index < COUNT; index++)
        {
            this->factors[index] += this->steps[index] * direction;
            sum += this->history[index] * this->factors[index];
        }
        const quint32 sample = static_cast<quint32>(error) + static_cast<quint32>(static_cast<qint32>(sum) >> this->shift);
        // The older half holds past values, the newer half holds the last sample and its differences.
        std::shift_left(this->steps.begin(), this->steps.begin() + 5, 1);
        this->steps[4] = GetSign(this->history[4]);
        this->steps[5] = GetSign(this->history[5]) * 2;
        this->steps[6] = GetSign(this->history[6]) * 2;
        this->steps[7] = GetSign(this->history[7]) * 4;
        std::shift_left(this->history.begin(), this->history.begin() + 5, 1);
        const quint32 first = sample - this->history[7];
        const quint32 second = first - this->history[6];
        const quint32 third = second - this->history[5];
        this->history[7] = sample;
        this->history[6] = first;
        this->history[5] = second;
        this->history[4] = third;
        this->lastError = error;
        return static_cast<qint32>(sample);
    }

private:
    static constexpr size_t COUNT = 8;

    // 1 or -1. Zero counts as positive.
    [[nodiscard]] static quint32 GetSign(quint32 value)
    {
        return static_cast<qint32>(value) < 0 ? ~0U : 1U;
    }

    // Without a sign, because the numbers may overflow.
    std::array<quint32, COUNT> factors{};
    std::array<quint32, COUNT> steps{};
    std::array<quint32, COUNT> history{};
    qint32 lastError = 0;
    unsigned shift;
};

struct NChannel
{
    NAdaptiveFilter filter;
    NSizeGuess small;
    NSizeGuess large;
    qint32 last = 0;
};

[[nodiscard]] qint32 ReadNumber(NLsbBitReader& bits, NChannel& channel)
{
    quint32 ones = 0;
    while(true)
    {
        constexpr unsigned STEP = 32;
        bits.Fill();
        const unsigned count = static_cast<unsigned>(std::countr_one(bits.Peek(STEP)));
        ones += count;
        if(count < STEP)
        {
            bits.Drop(count + 1);
            break;
        }
        bits.Drop(STEP);
        bits.CheckEnd();
    }
    const bool isLarge = ones > 0;
    const unsigned size = (isLarge ? channel.large : channel.small).GetBits();
    quint32 value = ((isLarge ? ones - 1 : 0) << size) + bits.Read(size);
    if(isLarge)
    {
        channel.large.Update(value);
        value += 1U << channel.small.GetBits();
    }
    channel.small.Update(value);
    return static_cast<qint32>((value & 1) != 0 ? (value >> 1) + 1 : 0U - (value >> 1));
}

}

NTtaBlock::NKey NTtaBlock::MakeKey(const QByteArray& password)
{
    constexpr quint64 POLYNOMIAL = 0x42F0E1EBA9EA3693;
    quint64 crc = ~0ULL;
    for(const char letter : password)
    {
        crc ^= static_cast<quint64>(static_cast<quint8>(letter)) << 56;
        for(int bit = 0; bit < 8; bit++)
        {
            crc = crc >> 63 != 0 ? crc << 1 ^ POLYNOMIAL : crc << 1;
        }
    }
    crc = ~crc;
    NKey key;
    for(size_t index = 0; index < key.size(); index++)
    {
        key[index] = static_cast<qint8>(crc >> (index * 8));
    }
    return key;
}

void NTtaBlock::Unpack(const QByteArray& packed, const NSoundFormat& format, const NKey& key, size_t count, NSampleSource::NSamples& out)
{
    const unsigned sampleSize = format.GetSampleSize();
    const NInputPtr input = MakeInput(std::make_unique<NMemorySource>(packed));
    NLsbBitReader bits(*input);
    std::vector<NChannel> channels(format.channels, NChannel{ NAdaptiveFilter(sampleSize, key), {}, {}, 0 });
    const size_t start = out.size();
    out.resize(start + count * format.channels);
    for(size_t index = 0; index < count; index++)
    {
        const std::span<qint32> samples = std::span(out).subspan(start + index * format.channels, format.channels);
        for(size_t number = 0; number < channels.size(); number++)
        {
            NChannel& channel = channels[number];
            const quint32 filtered = static_cast<quint32>(channel.filter.Process(ReadNumber(bits, channel)));
            // Most of the last sample is added again.
            const unsigned lessShift = sampleSize == 1 ? 4 : 5;
            const qint64 last = channel.last;
            const qint64 added = sampleSize == 4 ? last : (last * ((1 << lessShift) - 1)) >> lessShift;
            channel.last = static_cast<qint32>(filtered + static_cast<quint32>(added));
            samples[number] = channel.last;
        }
        // Each channel holds the difference to the next one.
        if(samples.size() > 1)
        {
            samples.back() = static_cast<qint32>(static_cast<quint32>(samples.back()) + static_cast<quint32>(samples[samples.size() - 2] / 2));
            for(size_t number = samples.size() - 1; number > 0; number--)
            {
                samples[number - 1] = static_cast<qint32>(static_cast<quint32>(samples[number]) - static_cast<quint32>(samples[number - 1]));
            }
        }
        constexpr size_t CHECK_STEP = 1024;
        if(index % CHECK_STEP == 0)
        {
            bits.CheckEnd();
        }
    }
    bits.CheckEnd();
}

}
