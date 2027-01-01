#include "NMonkeyPacker.h"

#include "NByteBuilder.h"
#include "NCrc32.h"
#include "NMonkeyFilters.h"
#include "NMonkeyNumbers.h"

namespace NoAdZip
{

namespace
{

using NNumbers = std::vector<qint32>;

// Splits a range by how likely each number is.
class NRangeWriter final
{
public:
    explicit NRangeWriter(NByteBuilder& out)
        : out(out)
    {
    }

    // One of the parts of a range that was cut into 2^16 pieces
    void WritePart(quint32 start, quint32 width)
    {
        constexpr unsigned SCALE_BITS = 16;
        Normalize();
        const quint32 unit = this->range >> SCALE_BITS;
        this->low += unit * start;
        this->range = unit * width;
    }

    // One of count values that are equally likely
    void WriteEven(quint32 value, quint32 count)
    {
        Normalize();
        const quint32 unit = this->range / count;
        this->low += unit * value;
        this->range = unit;
    }

    void WriteBits(quint32 value, unsigned size)
    {
        WriteEven(value, 1U << size);
    }

    void Finish()
    {
        constexpr size_t REST_SIZE = 3; // that the unpacking reads, too
        Normalize();
        const quint32 last = (this->low >> TOP_SHIFT) + 1;
        Flush(last > BYTE_MASK);
        this->out.AddU8(static_cast<quint8>(last));
        this->out.AddBytes(std::array<quint8, REST_SIZE>{});
    }

private:
    static constexpr quint32 TOP = 1U << 31;
    static constexpr quint32 BOTTOM = 1U << 23;
    static constexpr unsigned TOP_SHIFT = 23;
    static constexpr quint32 BYTE_MASK = 0xFF;

    // Writes the bytes that wait. A carry makes the first one larger, and the others zero.
    void Flush(bool hasCarry)
    {
        this->out.AddU8(static_cast<quint8>(this->waiting + (hasCarry ? 1 : 0)));
        for(; this->fullCount > 0; this->fullCount--)
        {
            this->out.AddU8(hasCarry ? 0 : BYTE_MASK);
        }
    }

    void Normalize()
    {
        while(this->range <= BOTTOM)
        {
            const bool hasCarry = (this->low & TOP) != 0;
            if(hasCarry || this->low < BYTE_MASK << TOP_SHIFT)
            {
                Flush(hasCarry);
                this->waiting = static_cast<quint8>(this->low >> TOP_SHIFT);
            }
            else
            {
                this->fullCount++; // a later carry can still change these bytes
            }
            this->low = this->low << 8 & (TOP - 1);
            this->range <<= 8;
        }
    }

    NByteBuilder& out;
    quint32 low = 0;
    quint32 range = TOP;
    quint8 waiting = 0;
    quint64 fullCount = 0;
};

// Writes the numbers of one channel. It knows how large the last ones were.
class NNumberWriter final
{
public:
    explicit NNumberWriter(NRangeWriter& range)
        : range(range)
    {
    }

    void Write(qint32 signedNumber)
    {
        constexpr unsigned HALF = 16;
        constexpr quint32 HALF_MASK = (1U << HALF) - 1;
        const quint32 bits = static_cast<quint32>(signedNumber);
        const quint32 number = signedNumber > 0 ? bits * 2 - 1 : 0U - bits * 2; // the lowest bit is the sign
        const quint32 pivot = std::max(this->sum >> 5, 1U);
        const quint32 high = number / pivot;
        const quint32 rest = number % pivot;
        WriteSymbol(std::min(high, NMonkeyNumbers::LAST_SYMBOL));
        if(high >= NMonkeyNumbers::LAST_SYMBOL)
        {
            this->range.WriteBits(high >> HALF, HALF);
            this->range.WriteBits(high & HALF_MASK, HALF);
        }
        if(pivot >> HALF == 0)
        {
            this->range.WriteEven(rest, pivot);
        }
        else
        {
            const unsigned shift = static_cast<unsigned>(std::bit_width(pivot)) - HALF;
            this->range.WriteEven(rest >> shift, (pivot >> shift) + 1);
            this->range.WriteBits(rest & ((1U << shift) - 1), shift);
        }
        this->sum += (number + 1) / 2 - ((this->sum + 16) >> 5);
    }

private:
    void WriteSymbol(quint32 symbol)
    {
        const NMonkeyNumbers::NSums& sums = NMonkeyNumbers::NEW_SUMS;
        if(symbol < NMonkeyNumbers::COMMON_COUNT)
        {
            this->range.WritePart(sums[symbol], sums[symbol + size_t{ 1 }] - sums[symbol]);
        }
        else
        {
            this->range.WritePart(sums.back() + symbol - static_cast<quint32>(NMonkeyNumbers::COMMON_COUNT), 1);
        }
    }

    NRangeWriter& range;
    quint32 sum = (1U << 10) * 16;
};

// Leaves the differences between the prediction and the samples.
void Predict(std::vector<NNumbers>& channels, int level)
{
    std::array<NMonkeyLastFilter, NMonkeyPacker::MAX_CHANNELS> filters{ NMonkeyLastFilter(false), NMonkeyLastFilter(false) };
    for(size_t index = 0; index < channels.front().size(); index++)
    {
        for(size_t channel = 0; channel < channels.size(); channel++)
        {
            const std::optional<qint64> other = channels.size() == 1 ? std::nullopt : std::optional(filters[1 - channel].GetResult());
            channels[channel][index] = filters[channel].Pack(channels[channel][index], other);
        }
    }
    for(NNumbers& numbers : channels)
    {
        for(const NMonkeyLongFilter::NSettings& filter : NMonkeyLongFilter::GetSettings(level) | std::views::reverse)
        {
            NMonkeyLongFilter(filter, true, false).Pack(numbers);
        }
    }
}

}

size_t NMonkeyPacker::GetBlockSize(int level)
{
    constexpr size_t USUAL = 73728;
    constexpr int EXTRA_HIGH = 4000;
    constexpr int INSANE = 5000;
    return level == INSANE ? USUAL * 16 : level == EXTRA_HIGH ? USUAL * 4
                                                              : USUAL;
}

std::vector<quint8> NMonkeyPacker::Pack(std::span<const qint32> samples, const NSoundFormat& format, int level)
{
    constexpr quint32 HAS_FLAGS = 0x80000000;
    constexpr quint32 IS_SILENT = 3; // one bit for each channel
    constexpr quint32 IS_SAME = 4;   // both channels
    const size_t count = samples.size() / format.channels;
    bool isSame = format.channels == 2;
    for(size_t index = 0; index < count && isSame; index++)
    {
        isSame = samples[index * 2] == samples[index * 2 + 1];
    }
    const bool isSilent = std::ranges::all_of(samples, [](qint32 sample)
                                              {
                                                  return sample == 0;
                                              });
    quint32 flags = 0;
    if(isSilent)
    {
        flags = format.channels == 1 ? 1 : IS_SILENT;
    }
    else if(isSame)
    {
        flags = IS_SAME;
    }

    std::vector<quint8> bytes;
    NSampleSource::Store(samples, format, bytes);
    const quint32 crc = NCrc32::Update(0, bytes.data(), bytes.size()) >> 1;
    NByteBuilder packed;
    packed.AddBe(crc | (flags != 0 ? HAS_FLAGS : 0));
    if(flags != 0)
    {
        packed.AddBe(flags);
    }
    NRangeWriter range(packed);
    if(!isSilent)
    {
        const bool isPair = format.channels == 2 && !isSame;
        std::vector<NNumbers> channels(isPair ? 2 : 1, NNumbers(count));
        for(size_t index = 0; index < count; index++)
        {
            const qint32 left = samples[index * format.channels];
            if(isPair)
            {
                const qint32 difference = samples[index * 2 + 1] - left;
                channels[0][index] = difference;
                channels[1][index] = left + difference / 2;
            }
            else
            {
                channels[0][index] = left;
            }
        }
        Predict(channels, level);
        std::vector<NNumberWriter> writers(channels.size(), NNumberWriter(range));
        for(size_t index = 0; index < count; index++)
        {
            for(size_t channel = 0; channel < channels.size(); channel++)
            {
                writers[channel].Write(channels[channel][index]);
            }
        }
    }
    range.Finish();
    return packed.GetBytes();
}

}
