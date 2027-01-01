#include "NDstBlock.h"

#include "NArchiveError.h"
#include "NMemorySource.h"
#include "NMsbBitReader.h"

namespace NoAdZip
{

namespace
{

constexpr size_t MAX_TABLES = 2 * NDstBlock::MAX_CHANNELS;
constexpr size_t BYTE_BITS = 8;

// Numbers that several channels can share: the factors of a filter, or how likely it is wrong
struct NTable
{
    std::vector<int> values;
};

struct NTableSet
{
    std::vector<NTable> tables;
    std::array<size_t, NDstBlock::MAX_CHANNELS> used{}; // by each channel
};

// How the numbers of a table are stored
struct NTableKind
{
    unsigned countBits = 0;
    unsigned valueBits = 0;
    bool hasSign = false;
    int start = 0;                               // added to values without a sign
    std::array<std::array<int, 3>, 3> factors{}; // for the three ways to guess a number from the ones before it
};

constexpr NTableKind FILTER_KIND{ 7, 9, true, 0, { { { -8, 0, 0 }, { -16, 8, 0 }, { -9, -5, 6 } } } };
constexpr NTableKind CHANCE_KIND{ 6, 7, false, 1, { { { -8, 0, 0 }, { -16, 8, 0 }, { -24, 24, -8 } } } };

void ReadUses(NMsbBitReader& bits, unsigned channels, NTableSet& set)
{
    size_t count = 1;
    if(bits.Read(1) == 0)
    {
        for(unsigned channel = 1; channel < channels; channel++)
        {
            const size_t used = bits.Read(static_cast<unsigned>(std::bit_width(count)));
            if(used > count || used >= MAX_TABLES)
            {
                ThrowDamaged();
            }
            set.used[channel] = used;
            count += used == count ? 1 : 0;
        }
    }
    set.tables.resize(count);
}

[[nodiscard]] int ReadValue(NMsbBitReader& bits, const NTableKind& kind)
{
    const int stored = static_cast<int>(bits.Read(kind.valueBits));
    const int limit = 1 << (kind.valueBits - 1);
    const int value = kind.hasSign && stored >= limit ? stored - 2 * limit : stored + kind.start;
    return value;
}

// The difference between a number and its guess: zero bits for the upper part, the lower bits, and the sign
[[nodiscard]] int ReadDifference(NMsbBitReader& bits, unsigned size)
{
    bits.Fill();
    const unsigned zeros = static_cast<unsigned>(std::countl_zero(bits.GetBits()));
    if(zeros >= NMsbBitReader::MIN_BITS - 1)
    {
        ThrowDamaged();
    }
    bits.Drop(zeros + 1);
    const int number = static_cast<int>(zeros << size | bits.Read(size));
    const bool isNegative = number != 0 && bits.Read(1) != 0;
    return isNegative ? -number : number;
}

void ReadTables(NMsbBitReader& bits, const NTableKind& kind, NTableSet& set)
{
    constexpr unsigned METHOD_BITS = 2;
    constexpr unsigned SIZE_BITS = 3;
    constexpr size_t MAX_ORDER = 3;
    for(NTable& table : set.tables)
    {
        const size_t count = bits.Read(kind.countBits) + 1;
        table.values.resize(count);
        const bool isPacked = bits.Read(1) != 0;
        const size_t order = isPacked ? bits.Read(METHOD_BITS) + 1 : count;
        if(isPacked && (order > MAX_ORDER || order > count))
        {
            ThrowDamaged();
        }
        for(int& value : std::span(table.values).first(order))
        {
            value = ReadValue(bits, kind);
        }
        const unsigned size = isPacked ? bits.Read(SIZE_BITS) : 0;
        for(size_t index = order; index < count; index++)
        {
            int sum = 0;
            for(size_t back = 0; back < order; back++)
            {
                sum += kind.factors[order - 1][back] * table.values[index - back - 1];
            }
            const int guess = sum >= 0 ? -((sum + 4) / 8) : (3 - sum) / 8;
            const int value = guess + ReadDifference(bits, size);
            const int limit = 1 << (kind.valueBits - (kind.hasSign ? 1 : 0));
            const bool isRight = kind.hasSign ? value >= -limit && value < limit : value >= kind.start && value < kind.start + limit;
            if(!isRight)
            {
                ThrowDamaged();
            }
            table.values[index] = value;
        }
    }
}

// Reads bits that take less space the better their value is known before.
class NArithmeticReader final
{
public:
    explicit NArithmeticReader(NMsbBitReader& bits)
        : bits(&bits)
        , value(bits.Read(VALUE_BITS))
    {
    }

    // chance: how likely the bit is 0, in 1/256
    [[nodiscard]] inline quint32 Read(quint32 chance)
    {
        const quint32 part = (this->range >> 8 | (this->range >> 7 & 1)) * chance;
        const quint32 rest = this->range - part;
        const bool isSet = this->value < rest;
        this->range = isSet ? rest : part;
        this->value -= isSet ? 0 : rest;
        const unsigned missing = VALUE_BITS - static_cast<unsigned>(std::bit_width(this->range));
        if(missing > 0)
        {
            this->range <<= missing;
            this->value = this->value << missing | this->bits->Read(missing);
        }
        return isSet ? 1 : 0;
    }

private:
    static constexpr unsigned VALUE_BITS = 12;

    NMsbBitReader* bits;
    quint32 range = (1U << VALUE_BITS) - 1;
    quint32 value;
};

// The sum of a filter for each value of 8 past bits, so that a bit needs 16 steps instead of 128
class NFilter final
{
public:
    static constexpr size_t PART_COUNT = 16;

    explicit NFilter(const std::vector<int>& factors)
    {
        for(size_t index = 0; index < factors.size(); index++)
        {
            std::array<qint16, 256>& part = this->parts[index / BYTE_BITS];
            for(size_t past = 0; past < part.size(); past++)
            {
                const bool isSet = (past >> (index % BYTE_BITS) & 1) != 0;
                part[past] = static_cast<qint16>(part[past] + (isSet ? factors[index] : -factors[index]));
            }
        }
    }

    // The newest bit is the lowest one of the first number.
    [[nodiscard]] inline int Predict(const std::array<quint64, 2>& past) const
    {
        int sum = 0;
        for(size_t index = 0; index < PART_COUNT; index++)
        {
            sum += this->parts[index][past[index / BYTE_BITS] >> (index % BYTE_BITS * BYTE_BITS) & 0xFF];
        }
        return sum;
    }

private:
    std::array<std::array<qint16, 256>, PART_COUNT> parts{};
};

void UnpackBits(NMsbBitReader& bits, unsigned channels, size_t count, std::span<quint8> out)
{
    constexpr quint64 START = 0xAAAAAAAAAAAAAAAA;
    constexpr quint32 EVEN = 128;
    constexpr unsigned CHANCE_SHIFT = 3;
    // Parts of a frame could use other tables, but no known program writes that.
    const bool isWhole = bits.Read(1) != 0 && bits.Read(1) != 0 && bits.Read(1) != 0;
    if(!isWhole)
    {
        ThrowUnsupported(QStringLiteral("DST"));
    }
    NTableSet filterSet;
    NTableSet chanceSet;
    const bool isSame = bits.Read(1) != 0;
    ReadUses(bits, channels, filterSet);
    if(isSame)
    {
        chanceSet = filterSet;
    }
    else
    {
        ReadUses(bits, channels, chanceSet);
    }
    std::array<bool, NDstBlock::MAX_CHANNELS> isEvenAtStart{};
    for(bool& isEven : std::span(isEvenAtStart).first(channels))
    {
        isEven = bits.Read(1) != 0;
    }
    ReadTables(bits, FILTER_KIND, filterSet);
    ReadTables(bits, CHANCE_KIND, chanceSet);
    bits.CheckEnd();
    if(bits.Read(1) != 0)
    {
        ThrowDamaged();
    }
    std::vector<NFilter> filters;
    for(const NTable& table : filterSet.tables)
    {
        filters.emplace_back(table.values);
    }
    std::array<std::array<quint64, 2>, NDstBlock::MAX_CHANNELS> past{};
    past.fill({ START, START });
    NArithmeticReader reader(bits);
    // The first bit has no meaning. Its chance comes from the first factor, with the bits in reverse.
    const quint32 first = static_cast<quint32>(filterSet.tables.front().values.front());
    quint32 firstChance = 1;
    for(unsigned bit = 0; bit < 7; bit++)
    {
        firstChance += (first >> bit & 1) << (6 - bit);
    }
    static_cast<void>(reader.Read(firstChance));
    for(size_t index = 0; index < count * BYTE_BITS; index++)
    {
        for(unsigned channel = 0; channel < channels; channel++)
        {
            const size_t used = filterSet.used[channel];
            std::array<quint64, 2>& state = past[channel];
            const int predicted = filters[used].Predict(state);
            quint32 chance = EVEN;
            if(!isEvenAtStart[channel] || index >= filterSet.tables[used].values.size())
            {
                const std::vector<int>& chances = chanceSet.tables[chanceSet.used[channel]].values;
                chance = static_cast<quint32>(chances[std::min(static_cast<size_t>(std::abs(predicted)) >> CHANCE_SHIFT, chances.size() - 1)]);
            }
            const quint32 bit = (predicted < 0 ? 1 : 0) ^ reader.Read(chance);
            out[index / BYTE_BITS * channels + channel] |= static_cast<quint8>(bit << (BYTE_BITS - 1 - index % BYTE_BITS));
            state[1] = state[1] << 1 | state[0] >> 63;
            state[0] = state[0] << 1 | bit;
        }
    }
}

}

void NDstBlock::Unpack(const QByteArray& packet, unsigned channels, size_t count, std::vector<quint8>& out)
{
    constexpr quint8 PACKED_FLAG = 0x80;
    const size_t start = out.size();
    const size_t size = count * channels;
    if(packet.isEmpty() || channels == 0 || channels > MAX_CHANNELS)
    {
        ThrowDamaged();
    }
    if((static_cast<quint8>(packet.front()) & PACKED_FLAG) == 0)
    {
        if(static_cast<size_t>(packet.size()) <= size)
        {
            ThrowDamaged();
        }
        out.insert(out.end(), packet.begin() + 1, packet.begin() + 1 + static_cast<qsizetype>(size));
        return;
    }
    const NInputPtr input = MakeInput(std::make_unique<NMemorySource>(packet));
    NMsbBitReader bits(*input);
    bits.Fill();
    bits.Drop(1);
    out.resize(start + size);
    UnpackBits(bits, channels, count, std::span(out).subspan(start));
}

}
