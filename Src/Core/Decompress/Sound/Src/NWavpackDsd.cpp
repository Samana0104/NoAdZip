#include "NWavpackDsd.h"

#include "NArchiveError.h"
#include "NByteParser.h"
#include "NWavpackBitFilter.h"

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

void UnpackBits(NByteParser& parser, size_t channelCount, NSamples& samples)
{
    const quint8 startRate = parser.ReadU8();
    if(parser.ReadU8() != NWavpackBitChances::RATE_STEP)
    {
        ThrowDamaged();
    }
    std::array<qint32, 256> chances = NWavpackBitChances::Make(startRate);
    std::vector<NWavpackBitFilter> filters;
    for(size_t channel = 0; channel < channelCount; channel++)
    {
        std::array<quint8, 5> start{};
        std::ranges::generate(start, [&parser]
                              {
                                  const quint8 level = parser.ReadU8();
                                  return level;
                              });
        filters.emplace_back(start, static_cast<qint16>(parser.ReadLe16()));
    }
    NRange range(parser);
    for(size_t index = 0; index < samples.size(); index += channelCount)
    {
        for(int bit = 0; bit < 8; bit++)
        {
            for(NWavpackBitFilter& filter : filters)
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
                NWavpackBitChances::Update(chance, isOne);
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
