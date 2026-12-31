#include "NWavpackDsd.h"

#include "NArchiveError.h"
#include "NByteParser.h"

namespace NoAdZip
{

namespace
{

using NSamples = NSampleSource::NSamples;

// Splits a range by how likely each value is. The packed data is a number inside of the range.
class NRange final
{
public:
    explicit NRange(NByteParser& parser)
        : parser(parser)
    {
        Restart();
    }

    void Restart()
    {
        this->low = 0;
        this->high = ~0U;
        for(int index = 0; index < 4; index++)
        {
            this->value = this->value << 8 | ReadByte();
        }
    }

    [[nodiscard]] quint32 GetSize() const
    {
        return this->high - this->low;
    }

    [[nodiscard]] quint32 GetOffset() const
    {
        return this->value - this->low;
    }

    // Keeps only a part of the range.
    void Narrow(quint32 start, quint32 last)
    {
        this->high = this->low + last;
        this->low += start;
        constexpr quint32 TOP = 0xFF000000;
        while(((this->low ^ this->high) & TOP) == 0)
        {
            this->value = this->value << 8 | ReadByte();
            this->high = this->high << 8 | 0xFF;
            this->low <<= 8;
        }
    }

private:
    [[nodiscard]] quint32 ReadByte()
    {
        // A few bytes past the end are normal.
        constexpr int MAX_MISSING = 16;
        const bool hasByte = this->parser.GetLeft() > 0;
        this->missing += hasByte ? 0 : 1;
        if(this->missing > MAX_MISSING)
        {
            ThrowDamaged();
        }
        return hasByte ? this->parser.ReadU8() : 0;
    }

    NByteParser& parser;
    quint32 low = 0;
    quint32 high = 0;
    quint32 value = 0;
    int missing = 0;
};

// Whole bytes. How likely they are depends on the last byte of the channel.
void UnpackBytes(NByteParser& parser, size_t channelCount, NSamples& samples)
{
    constexpr quint8 MAX_HISTORY_BITS = 5;
    constexpr size_t VALUES = 256;
    constexpr quint8 PLAIN = 0xFF;
    const quint8 historyBits = parser.ReadU8();
    if(historyBits > MAX_HISTORY_BITS)
    {
        ThrowDamaged();
    }
    const size_t binCount = size_t{ 1 } << historyBits;
    const quint8 maxChance = parser.ReadU8();
    std::vector<quint8> chances;
    while(chances.size() < binCount * VALUES)
    {
        const quint8 code = parser.ReadU8();
        if(maxChance < PLAIN && code > maxChance)
        {
            chances.insert(chances.end(), code - maxChance, 0);
        }
        else if(maxChance < PLAIN && code == 0)
        {
            ThrowDamaged();
        }
        else
        {
            chances.push_back(code);
        }
    }
    if(chances.size() != binCount * VALUES || (maxChance < PLAIN && parser.ReadU8() != 0))
    {
        ThrowDamaged();
    }
    struct NBin
    {
        std::array<quint32, VALUES + 1> starts{};
        std::vector<quint8> values; // for each part of the range
    };
    std::vector<NBin> bins(binCount);
    for(size_t index = 0; index < binCount; index++)
    {
        for(size_t value = 0; value < VALUES; value++)
        {
            const quint8 chance = chances[index * VALUES + value];
            bins[index].starts[value + 1] = bins[index].starts[value] + chance;
            bins[index].values.insert(bins[index].values.end(), chance, static_cast<quint8>(value));
        }
    }

    NRange range(parser);
    std::array<size_t, 2> history{};
    for(size_t index = 0; index < samples.size(); index++)
    {
        size_t& last = history[index % channelCount];
        const NBin& bin = bins[last];
        const quint32 total = static_cast<quint32>(bin.values.size());
        if(total == 0)
        {
            ThrowDamaged();
        }
        quint32 unit = range.GetSize() / total;
        if(unit == 0)
        {
            range.Restart();
            unit = range.GetSize() / total;
        }
        const quint32 place = range.GetOffset() / unit;
        if(place >= total)
        {
            ThrowDamaged();
        }
        const quint8 value = bin.values[place];
        range.Narrow(bin.starts[value] * unit, bin.starts[value + size_t{ 1 }] * unit - 1);
        samples[index] = value;
        last = value & (binCount - 1);
    }
}

// Single bits. Filters guess the next one.
class NBitFilter final
{
public:
    static constexpr int PRECISION = 20;

    explicit NBitFilter(NByteParser& parser)
    {
        for(qint32* const filter : { &this->fast, &this->first, &this->second, &this->third, &this->slow })
        {
            *filter = static_cast<qint32>(parser.ReadU8()) << (PRECISION - 8);
        }
        this->factor = static_cast<qint16>(parser.ReadLe16());
        UpdateGuess();
    }

    [[nodiscard]] size_t GetIndex() const
    {
        constexpr int INDEX_SHIFT = 8;
        return static_cast<size_t>(this->guess >> INDEX_SHIFT) & 0xFF;
    }

    void Add(bool isOne)
    {
        constexpr qint32 ONE = 1 << PRECISION;
        const qint32 mask = isOne ? -1 : 0;
        const qint32 target = isOne ? ONE : 0;
        this->byte = this->byte << 1 | (isOne ? 1 : 0);
        // The factor changes if the slope would have changed the guess.
        const qint32 after = this->guess + this->slope * 8;
        const bool isChanged = ((after ^ (after - this->slope * 16)) < 0);
        if(isChanged)
        {
            this->factor += (after ^ mask) < 0 ? -1 : 1;
        }
        this->fast += (target - this->fast) >> 6;
        this->first += (target - this->first) >> 4;
        this->second += (this->first - this->second) >> 4;
        this->third += (this->second - this->third) >> 4;
        const qint32 step = (this->third - this->slow) >> 4;
        this->slow += step;
        this->slope += (step - this->slope) >> 3;
        UpdateGuess();
    }

    // Returns the last 8 bits.
    [[nodiscard]] qint32 TakeByte()
    {
        this->factor -= (this->factor + 512) >> 10;
        UpdateGuess();
        return static_cast<qint32>(this->byte & 0xFF);
    }

private:
    void UpdateGuess()
    {
        this->guess = this->fast - this->slow + static_cast<qint32>((qint64{ this->slope } * this->factor) >> 2);
    }

    qint32 fast = 0;
    qint32 first = 0;
    qint32 second = 0;
    qint32 third = 0;
    qint32 slow = 0;
    qint32 slope = 0;
    qint32 factor = 0;
    qint32 guess = 0;
    quint32 byte = 0;
};

// How likely a one is, for each guess of the filters
[[nodiscard]] std::array<qint32, 256> MakeChances(quint8 startRate, quint8 rateStep)
{
    constexpr qint32 START = 0x808000;
    constexpr qint32 DOWN = 0x00010000;
    constexpr qint32 WHOLE = 0x100FFFF;
    std::array<qint32, 256> chances{};
    qint32 value = START;
    int rate = startRate << 8;
    const auto lower = [&value](int count)
    {
        for(; count > 0; count--)
        {
            value += (DOWN - value) >> 8;
        }
    };
    lower((rate + 128) >> 8);
    for(size_t index = 0; index < chances.size() / 2; index++)
    {
        chances[index] = value;
        chances[chances.size() - 1 - index] = WHOLE - value;
        if(value > DOWN)
        {
            constexpr int MAX_RATE = 1 << 20; // the value does not change any more
            rate = std::min(rate + ((rate * rateStep + 128) >> 8), MAX_RATE);
            lower((rate + 64) >> 7);
        }
    }
    return chances;
}

void UnpackBits(NByteParser& parser, size_t channelCount, NSamples& samples)
{
    constexpr qint32 UP = 0x010000FE;
    constexpr qint32 DOWN = 0x00010000;
    constexpr quint8 KNOWN_STEP = 20;
    const quint8 startRate = parser.ReadU8();
    const quint8 rateStep = parser.ReadU8();
    if(rateStep != KNOWN_STEP)
    {
        ThrowDamaged();
    }
    std::array<qint32, 256> chances = MakeChances(startRate, rateStep);
    std::vector<NBitFilter> filters;
    for(size_t channel = 0; channel < channelCount; channel++)
    {
        filters.emplace_back(parser);
    }
    NRange range(parser);
    for(size_t index = 0; index < samples.size(); index += channelCount)
    {
        for(int bit = 0; bit < 8; bit++)
        {
            for(NBitFilter& filter : filters)
            {
                qint32& chance = chances[filter.GetIndex()];
                const quint32 split = (range.GetSize() >> 8) * static_cast<quint32>(chance >> 16);
                const bool isOne = range.GetOffset() <= split;
                if(isOne)
                {
                    range.Narrow(0, split);
                }
                else
                {
                    range.Narrow(split + 1, range.GetSize());
                }
                chance += ((isOne ? UP : DOWN) - chance) >> 8;
                filter.Add(isOne);
            }
        }
        for(size_t channel = 0; channel < channelCount; channel++)
        {
            samples[index + channel] = filters[channel].TakeByte();
        }
    }
}

}

NSampleSource::NSamples NWavpackDsd::Unpack(const QByteArray& packed, size_t count, size_t channelCount)
{
    enum NMode
    {
        PLAIN = 0,
        BYTES = 1,
        BITS = 3
    };
    NByteParser parser(packed);
    static_cast<void>(parser.ReadU8()); // how fast the sound is, which the file knows too
    const quint8 mode = parser.ReadU8();
    NSamples samples(count * channelCount);
    if(mode == PLAIN)
    {
        std::ranges::generate(samples, [&parser]
                              {
                                  const quint8 value = parser.ReadU8();
                                  return value;
                              });
    }
    else if(mode == BYTES)
    {
        UnpackBytes(parser, channelCount, samples);
    }
    else if(mode == BITS)
    {
        UnpackBits(parser, channelCount, samples);
    }
    else
    {
        ThrowDamaged();
    }
    return samples;
}

}
