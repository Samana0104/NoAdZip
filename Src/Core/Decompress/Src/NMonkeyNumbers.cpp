#include "NMonkeyNumbers.h"

#include "NArchiveError.h"
#include "NMemorySource.h"

namespace NoAdZip
{

namespace
{

constexpr int RANGE_VERSION = 3900; // the first one with a range coder
constexpr int MIXED_VERSION = 3930; // the numbers of both channels come in turn
constexpr int PIVOT_VERSION = 3990;
constexpr int BLOCK_VERSION = 3860; // older ones look at the last 64 numbers
constexpr unsigned MAX_BITS = 24;
constexpr unsigned EXTRA_BITS = 7; // of the range coder

// How often the first symbols come, as sums out of 65536. The other symbols come once.
constexpr size_t COMMON_COUNT = 21;
using NSums = std::array<quint32, COMMON_COUNT + 1>;
constexpr NSums OLD_SUMS{ 0, 14824, 28224, 39348, 47855, 53994, 58171, 60926, 62682, 63786, 64463, 64878, 65126, 65276, 65365, 65419, 65450, 65469, 65480, 65487, 65491, 65493 };
constexpr NSums NEW_SUMS{ 0, 19578, 36160, 48417, 56323, 60899, 63265, 64435, 64971, 65232, 65351, 65416, 65447, 65466, 65476, 65482, 65485, 65488, 65490, 65491, 65492, 65493 };
constexpr quint32 LAST_SYMBOL = 63; // the real number follows

// The lowest bit is the sign.
[[nodiscard]] qint32 ToSigned(quint32 number)
{
    return static_cast<qint32>((number & 1) != 0 ? (number >> 1) + 1 : 0U - (number >> 1));
}

[[nodiscard]] unsigned GetLogarithm(quint32 number)
{
    return number == 0 ? 0 : static_cast<unsigned>(std::bit_width(number)) - 1;
}

}

NMonkeyNumbers::NMonkeyNumbers(QByteArray packed, size_t skippedBits, int version)
    : data(std::move(packed))
    , input(MakeInput(std::make_unique<NMemorySource>(this->data)))
    , bits(*this->input)
    , version(version)
{
    constexpr quint32 HAS_FLAGS = 0x80000000;
    constexpr int FLAGS_VERSION = 3820; // later ones have flags
    for(size_t left = skippedBits; left > 0; left -= std::min<size_t>(left, 8))
    {
        static_cast<void>(this->bits.Read(static_cast<unsigned>(std::min<size_t>(left, 8))));
    }
    this->crc = this->bits.Read(32);
    qsizetype used = static_cast<qsizetype>(skippedBits / 8) + 4;
    if(version > FLAGS_VERSION && (this->crc & HAS_FLAGS) != 0)
    {
        this->crc &= ~HAS_FLAGS;
        this->flags = this->bits.Read(32);
        used += 4;
    }
    this->bits.CheckEnd();
    if(version >= RANGE_VERSION)
    {
        this->pos = used + 1; // the first byte has no meaning
        StartRange();
    }
}

quint32 NMonkeyNumbers::GetCrc() const
{
    return this->crc;
}

quint32 NMonkeyNumbers::GetFlags() const
{
    return this->flags;
}

void NMonkeyNumbers::Read(std::span<std::vector<qint32>> channels)
{
    constexpr size_t CHECK_STEP = 1024;
    std::array<NSize, 2> sizes;
    const auto read = [this, &channels, &sizes](size_t channel, size_t index)
    {
        const quint32 number = this->version >= PIVOT_VERSION ? ReadWithPivot(sizes[channel]) : this->version >= RANGE_VERSION ? ReadWithBits(sizes[channel])
                                                                                                                               : ReadOld(sizes[channel]);
        channels[channel][index] = ToSigned(number);
        if(index % CHECK_STEP == 0 && this->version < RANGE_VERSION)
        {
            this->bits.CheckEnd();
        }
    };
    if(this->version >= MIXED_VERSION)
    {
        for(size_t index = 0; index < channels.front().size(); index++)
        {
            for(size_t channel = 0; channel < channels.size(); channel++)
            {
                read(channel, index);
            }
        }
        return;
    }
    for(size_t channel = 0; channel < channels.size(); channel++)
    {
        if(channel > 0 && this->version >= RANGE_VERSION)
        {
            Normalize();
            this->pos--;
            StartRange();
        }
        if(this->version < BLOCK_VERSION)
        {
            ReadOldest(channels[channel]);
            continue;
        }
        for(size_t index = 0; index < channels[channel].size(); index++)
        {
            read(channel, index);
        }
    }
    if(this->version < RANGE_VERSION)
    {
        this->bits.CheckEnd();
    }
}

quint32 NMonkeyNumbers::ReadZeros()
{
    constexpr unsigned STEP = 32;
    quint32 count = 0;
    while(true)
    {
        this->bits.Fill();
        const quint32 next = this->bits.Peek(STEP);
        if(next != 0)
        {
            const unsigned zeros = static_cast<unsigned>(std::countl_zero(next));
            this->bits.Drop(zeros + 1);
            return count + zeros;
        }
        this->bits.Drop(STEP);
        this->bits.CheckEnd();
        count += STEP;
    }
}

quint32 NMonkeyNumbers::ReadPlainRice(unsigned size)
{
    const quint32 high = ReadZeros();
    return (high << size) + this->bits.Read(size);
}

void NMonkeyNumbers::ReadOldest(std::vector<qint32>& numbers)
{
    constexpr size_t START_COUNT = 5;
    constexpr unsigned START_BITS = 10;
    constexpr size_t WINDOW = 64; // the size comes from this many numbers
    std::vector<quint32> values(numbers.size());
    quint32 sum = 0;
    unsigned size = START_BITS;
    for(size_t index = 0; index < std::min(values.size(), WINDOW); index++)
    {
        values[index] = ReadPlainRice(size);
        sum += values[index];
        if(index + 1 >= START_COUNT)
        {
            size = GetLogarithm(sum / static_cast<quint32>((index + 1) * 2)) + 1;
        }
        if(size >= MAX_BITS)
        {
            ThrowDamaged();
        }
    }
    size = GetLogarithm(sum >> 7) + 1;
    quint64 most = 1ULL << (size + 7);
    quint64 least = 1ULL << (size + 6);
    for(size_t index = WINDOW; index < values.size(); index++)
    {
        values[index] = ReadPlainRice(size);
        sum += values[index] - values[index - WINDOW];
        while(sum < least)
        {
            size--;
            least = size == 0 ? 0 : least >> 1;
            most >>= 1;
        }
        while(sum >= most)
        {
            size++;
            if(size > MAX_BITS)
            {
                ThrowDamaged();
            }
            most <<= 1;
            least = least == 0 ? 128 : least << 1;
        }
        constexpr size_t CHECK_STEP = 1024;
        if(index % CHECK_STEP == 0)
        {
            this->bits.CheckEnd();
        }
    }
    std::ranges::transform(values, numbers.begin(), ToSigned);
}

quint32 NMonkeyNumbers::ReadOld(NSize& size)
{
    constexpr int STEP_VERSION = 3880; // later ones write large numbers in steps
    constexpr quint32 STEP = 16;
    constexpr unsigned STEP_BITS = 4;
    quint32 high = ReadZeros();
    while(this->version > STEP_VERSION && high >= STEP && size.bits <= MAX_BITS + 1)
    {
        high -= STEP;
        size.bits += STEP_BITS;
    }
    if(size.bits > MAX_BITS + 1)
    {
        ThrowDamaged();
    }
    const quint32 number = (high << size.bits) + this->bits.Read(size.bits);
    size.sum += number - ((size.sum + 8) >> 4);
    if(size.sum < (size.bits == 0 ? 0 : 1U << (size.bits + 4)))
    {
        size.bits--;
    }
    else if(size.sum >= 1U << (size.bits + 5) && size.bits < MAX_BITS)
    {
        size.bits++;
    }
    return number;
}

void NMonkeyNumbers::StartRange()
{
    this->buffer = ReadByte();
    this->low = this->buffer >> (8 - EXTRA_BITS);
    this->range = 1U << EXTRA_BITS;
}

quint8 NMonkeyNumbers::ReadByte()
{
    // The last numbers can need a few bytes more than there are.
    constexpr qsizetype MAX_MISSING = 16;
    const bool hasByte = this->pos < this->data.size();
    if(this->pos >= this->data.size() + MAX_MISSING)
    {
        ThrowDamaged();
    }
    const quint8 value = hasByte ? static_cast<quint8>(this->data.at(this->pos)) : 0;
    this->pos++;
    return value;
}

void NMonkeyNumbers::Normalize()
{
    constexpr quint32 BOTTOM = 1U << 23;
    while(this->range <= BOTTOM)
    {
        this->buffer = this->buffer << 8 | ReadByte();
        this->low = this->low << 8 | (this->buffer >> 1 & 0xFF);
        this->range <<= 8;
    }
}

quint32 NMonkeyNumbers::ReadEven(quint32 count)
{
    Normalize();
    const quint32 unit = this->range / count;
    const quint32 value = this->low / unit;
    this->low -= unit * value;
    this->range = unit;
    return value;
}

quint32 NMonkeyNumbers::ReadBits(unsigned size)
{
    const quint32 value = ReadEven(1U << size);
    return value;
}

quint32 NMonkeyNumbers::ReadSymbol(bool isNew)
{
    constexpr unsigned SCALE_BITS = 16;
    const NSums& sums = isNew ? NEW_SUMS : OLD_SUMS;
    Normalize();
    const quint32 unit = this->range >> SCALE_BITS;
    const quint32 place = this->low / unit;
    quint32 start = place;
    quint32 width = 1;
    quint32 symbol = place - sums.back() + COMMON_COUNT;
    if(place >> SCALE_BITS != 0)
    {
        ThrowDamaged();
    }
    if(place < sums.back())
    {
        symbol = 0;
        while(sums[symbol + 1] <= place)
        {
            symbol++;
        }
        start = sums[symbol];
        width = sums[symbol + 1] - start;
    }
    this->low -= unit * start;
    this->range = unit * width;
    return symbol;
}

quint32 NMonkeyNumbers::ReadWithBits(NSize& size)
{
    constexpr int LONG_VERSION = 3910; // reads large numbers in two parts
    constexpr unsigned HALF = 16;
    constexpr unsigned MAX_OLD_BITS = 23;
    constexpr unsigned MAX_NEW_BITS = 31;
    quint32 high = ReadSymbol(false);
    unsigned lowBits = size.bits == 0 ? 0 : size.bits - 1;
    if(high == LAST_SYMBOL)
    {
        lowBits = ReadBits(5);
        high = 0;
    }
    quint32 number = 0;
    if(lowBits <= HALF || this->version < LONG_VERSION)
    {
        if(lowBits > MAX_OLD_BITS)
        {
            ThrowDamaged();
        }
        number = ReadBits(lowBits);
    }
    else
    {
        static_assert(MAX_NEW_BITS == (1U << 5) - 1);
        number = ReadBits(HALF);
        number |= ReadBits(lowBits - HALF) << HALF;
    }
    number += high << lowBits;
    size.sum += (number + 1) / 2 - ((size.sum + 16) >> 5);
    if(size.sum < (size.bits == 0 ? 0 : 1U << (size.bits + 4)))
    {
        size.bits--;
    }
    else if(size.sum >= 1U << (size.bits + 5) && size.bits < MAX_BITS)
    {
        size.bits++;
    }
    return number;
}

quint32 NMonkeyNumbers::ReadWithPivot(NSize& size)
{
    constexpr unsigned HALF = 16;
    const quint32 pivot = std::max(size.sum >> 5, 1U);
    quint32 high = ReadSymbol(true);
    if(high == LAST_SYMBOL)
    {
        high = ReadBits(HALF) << HALF;
        high |= ReadBits(HALF);
    }
    quint32 rest = 0;
    if(pivot >> HALF == 0)
    {
        rest = ReadEven(pivot);
    }
    else
    {
        const unsigned shift = static_cast<unsigned>(std::bit_width(pivot)) - HALF;
        rest = ReadEven((pivot >> shift) + 1) << shift;
        rest += ReadBits(shift);
    }
    const quint32 number = rest + high * pivot;
    size.sum += (number + 1) / 2 - ((size.sum + 16) >> 5);
    return number;
}

}
