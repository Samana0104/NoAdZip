#include "NDracoInput.h"

#include <QtEndian>

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 MAX_COUNT = 20'000'000;
constexpr quint32 BYTE_VALUES = 256;
constexpr quint32 FLAG_BASE = 4096;

// The start of a range coder, which is at the end of the buffer
struct NCoderStart
{
    quint32 state = 0;
    size_t left = 0;
};

[[nodiscard]] NCoderStart ReadStart(std::span<const quint8> data, quint32 base)
{
    constexpr int SIZE_SHIFT = 6;
    constexpr int BITS = 8;
    if(data.empty())
    {
        ThrowDamaged();
    }
    const size_t size = static_cast<size_t>(data.back() >> SIZE_SHIFT) + 1;
    if(size > data.size())
    {
        ThrowDamaged();
    }
    NCoderStart start{ 0, data.size() - size };
    for(size_t index = 0; index < size; index++)
    {
        start.state |= static_cast<quint32>(data[start.left + index]) << (index * BITS);
    }
    start.state = (start.state & ((1U << (size * BITS - 2)) - 1)) + base;
    return start;
}

// Reads symbols with a table of their probabilities.
class NSymbolReader final
{
public:
    NSymbolReader(NDracoInput& input, int precisionBits)
        : precisionBits(precisionBits)
        , base(4U << precisionBits)
    {
        constexpr quint32 SKIP = 3;
        constexpr int CHANCE_SHIFT = 2;
        constexpr int BITS = 8;
        const quint32 count = input.ReadCount();
        const quint32 total = 1U << precisionBits;
        quint32 sum = 0;
        this->table.reserve(total);
        for(quint32 symbol = 0; symbol < count; symbol++)
        {
            const quint8 head = input.ReadU8();
            const quint32 extra = head & SKIP;
            quint32 chance = head >> CHANCE_SHIFT;
            if(extra == SKIP)
            {
                symbol += chance; // that many more symbols do not occur
                continue;
            }
            for(quint32 index = 0; index < extra; index++)
            {
                chance |= static_cast<quint32>(input.ReadU8()) << (BITS * (index + 1) - CHANCE_SHIFT);
            }
            if(chance > total - sum)
            {
                ThrowDamaged();
            }
            this->table.insert(this->table.end(), chance, { symbol, chance, sum });
            sum += chance;
        }
        // A list of numbers that is empty has no symbols.
        if(sum != total && count != 0)
        {
            ThrowDamaged();
        }
        this->data = input.ReadBytes(input.ReadNumber());
        if(!this->table.empty())
        {
            const NCoderStart start = ReadStart(this->data, this->base);
            this->state = start.state;
            this->left = start.left;
        }
    }

    [[nodiscard]] quint32 Read()
    {
        if(this->table.empty())
        {
            ThrowDamaged();
        }
        while(this->state < this->base && this->left > 0)
        {
            this->state = this->state * BYTE_VALUES + this->data[--this->left];
        }
        const NSlot& slot = this->table[this->state & ((1U << this->precisionBits) - 1)];
        this->state = (this->state >> this->precisionBits) * slot.chance + (this->state & ((1U << this->precisionBits) - 1)) - slot.start;
        return slot.symbol;
    }

private:
    struct NSlot
    {
        quint32 symbol;
        quint32 chance;
        quint32 start;
    };

    int precisionBits;
    quint32 base;
    std::vector<NSlot> table;
    std::span<const quint8> data;
    size_t left = 0;
    quint32 state = 0;
};

}

NDracoInput::NDracoInput(std::span<const quint8> data)
    : data(data)
{
}

quint8 NDracoInput::ReadU8()
{
    const quint8 value = ReadBytes(1)[0];
    return value;
}

quint32 NDracoInput::ReadU32()
{
    const quint32 value = qFromLittleEndian<quint32>(ReadBytes(sizeof(quint32)).data());
    return value;
}

float NDracoInput::ReadFloat()
{
    const float value = qFromLittleEndian<float>(ReadBytes(sizeof(float)).data());
    return value;
}

quint64 NDracoInput::ReadNumber()
{
    constexpr int BITS = 7;
    constexpr int MAX_SHIFT = 63;
    constexpr quint8 MORE = 0x80;
    quint64 number = 0;
    for(int shift = 0; shift <= MAX_SHIFT; shift += BITS)
    {
        const quint8 value = ReadU8();
        number |= static_cast<quint64>(value & (MORE - 1)) << shift;
        if(value < MORE)
        {
            break;
        }
    }
    return number;
}

quint32 NDracoInput::ReadCount()
{
    const quint64 count = ReadNumber();
    if(count > MAX_COUNT)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    return static_cast<quint32>(count);
}

std::span<const quint8> NDracoInput::ReadBytes(quint64 size)
{
    if(size > this->data.size() - this->pos)
    {
        ThrowDamaged();
    }
    const std::span<const quint8> bytes = this->data.subspan(this->pos, static_cast<size_t>(size));
    this->pos += static_cast<size_t>(size);
    return bytes;
}

std::span<const quint8> NDracoInput::GetRest() const
{
    return this->data.subspan(this->pos);
}

std::vector<quint32> NDracoInput::ReadSymbols(size_t count, size_t width)
{
    constexpr quint8 WITH_SIZES = 0;
    constexpr quint8 WHOLE = 1;
    constexpr int SIZE_PRECISION = 12;
    constexpr int MAX_PRECISION = 20;
    constexpr int MAX_BITS = 32;
    constexpr int MAX_SYMBOL_BITS = 18;
    std::vector<quint32> symbols;
    if(count == 0)
    {
        return symbols;
    }
    const quint8 scheme = ReadU8();
    symbols.reserve(count);
    if(scheme == WITH_SIZES)
    {
        NSymbolReader sizes(*this, SIZE_PRECISION);
        NDracoBits bits(GetRest());
        for(size_t index = 0; index < count; index += width)
        {
            const quint32 size = sizes.Read();
            if(size > MAX_BITS)
            {
                ThrowDamaged();
            }
            for(size_t item = 0; item < width; item++)
            {
                symbols.push_back(bits.Read(static_cast<int>(size)));
            }
        }
        this->pos += bits.GetUsedBytes();
    }
    else if(scheme == WHOLE)
    {
        const int bitCount = ReadU8();
        if(bitCount == 0 || bitCount > MAX_SYMBOL_BITS)
        {
            ThrowDamaged();
        }
        NSymbolReader reader(*this, std::clamp(3 * bitCount / 2, SIZE_PRECISION, MAX_PRECISION));
        for(size_t index = 0; index < count; index++)
        {
            symbols.push_back(reader.Read());
        }
    }
    else
    {
        ThrowDamaged();
    }
    return symbols;
}

NDracoBits::NDracoBits(std::span<const quint8> data)
    : data(data)
{
}

quint32 NDracoBits::Read(int count)
{
    constexpr size_t BITS = 8;
    if(static_cast<size_t>(count) > this->data.size() * BITS - this->pos)
    {
        ThrowDamaged();
    }
    quint32 value = 0;
    for(int bit = 0; bit < count; bit++)
    {
        value |= static_cast<quint32>(this->data[this->pos / BITS] >> (this->pos % BITS) & 1) << bit;
        this->pos++;
    }
    return value;
}

size_t NDracoBits::GetUsedBytes() const
{
    constexpr size_t BITS = 8;
    return (this->pos + BITS - 1) / BITS;
}

NDracoFlags::NDracoFlags(NDracoInput& input)
{
    const quint32 zeroChance = input.ReadU8();
    this->data = input.ReadBytes(input.ReadNumber());
    const NCoderStart start = ReadStart(this->data, FLAG_BASE);
    this->state = start.state;
    this->left = start.left;
    this->oneChance = BYTE_VALUES - zeroChance;
}

bool NDracoFlags::Read()
{
    if(this->data.empty())
    {
        ThrowDamaged();
    }
    if(this->state < FLAG_BASE && this->left > 0)
    {
        this->state = this->state * BYTE_VALUES + this->data[--this->left];
    }
    const quint32 high = this->state / BYTE_VALUES * this->oneChance;
    const quint32 rest = this->state % BYTE_VALUES;
    const bool isOne = rest < this->oneChance;
    this->state = isOne ? high + rest : this->state - high - this->oneChance;
    return isOne;
}

}
