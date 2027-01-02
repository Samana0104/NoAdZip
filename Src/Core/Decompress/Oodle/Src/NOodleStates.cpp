#include "NOodleStates.h"

namespace NoAdZip
{

namespace
{

constexpr size_t STATE_COUNT = 5;

// Reads bits from the lowest one of each byte. Bits behind the end are zero.
template <bool isBackward>
class NStateBits final
{
public:
    explicit NStateBits(std::span<const quint8> data)
        : data(data)
    {
    }

    [[nodiscard]] quint32 Read(unsigned count)
    {
        if(this->count < count)
        {
            Fill();
        }
        const quint32 value = static_cast<quint32>(this->bits & ((quint64{ 1 } << count) - 1));
        this->bits >>= count;
        this->count -= count;
        return value;
    }

    [[nodiscard]] size_t GetUsedBytes() const
    {
        return this->position - this->count / 8;
    }

private:
    void Fill()
    {
        if(this->position + sizeof(quint64) <= this->data.size())
        {
            const quint64 value = isBackward ? qFromBigEndian<quint64>(this->data.data() + this->data.size() - this->position - sizeof(quint64)) : qFromLittleEndian<quint64>(this->data.data() + this->position);
            this->bits |= value << this->count;
            this->position += (63 - this->count) / 8;
            this->count |= 56;
            return;
        }
        while(this->count <= 56)
        {
            const quint64 byte = this->position < this->data.size() ? this->data[isBackward ? this->data.size() - 1 - this->position : this->position] : 0;
            this->bits |= byte << this->count;
            this->position++;
            this->count += 8;
        }
    }

    std::span<const quint8> data;
    size_t position = 0; // in bytes
    quint64 bits = 0;
    unsigned count = 0;
};

}

// Each symbol is at least as frequent as the one before.
std::vector<NOodleStates::NWeight> NOodleStates::ReadSparseWeights(NOodleCodes::NBits& bits, unsigned stateBits)
{
    std::array<bool, 256> isUsed{};
    const auto readSymbol = [&bits, &isUsed]
    {
        const quint8 symbol = static_cast<quint8>(bits.Read(8));
        if(std::exchange(isUsed[symbol], true))
        {
            ThrowDamaged();
        }
        return symbol;
    };
    const unsigned total = 1U << stateBits;
    const unsigned count = bits.Read(3) + 1;
    const unsigned changeBits = bits.Read(static_cast<unsigned>(std::bit_width(stateBits)));
    if(changeBits == 0 || changeBits > stateBits)
    {
        ThrowDamaged();
    }
    std::vector<NWeight> weights;
    unsigned weight = 0;
    unsigned sum = 0;
    for(unsigned index = 0; index < count; index++)
    {
        const quint8 symbol = readSymbol();
        weight += bits.Read(changeBits);
        sum += weight;
        if(weight == 0 || sum >= total)
        {
            ThrowDamaged();
        }
        weights.push_back({ symbol, weight });
    }
    // The last one gets what is left.
    if(total - sum < weight || total - sum < 2)
    {
        ThrowDamaged();
    }
    weights.push_back({ readSymbol(), total - sum });
    std::ranges::sort(weights, {}, &NWeight::symbol);
    return weights;
}

std::vector<NOodleStates::NWeight> NOodleStates::ReadWeights(NOodleCodes::NBits& bits, unsigned stateBits)
{
    constexpr unsigned MAX_EXTRA_BITS = 15;
    constexpr int FIRST_AVERAGE = 6; // four times the average
    const unsigned total = 1U << stateBits;
    const unsigned lowBits = bits.Read(3);
    const unsigned count = bits.Read(8) + 1;
    if(count < 2)
    {
        ThrowDamaged();
    }
    const unsigned gapCount = NOodleCodes::ReadGapCount(bits, count);
    std::vector<quint8> numbers(count + gapCount);
    for(quint8& number : numbers)
    {
        number = static_cast<quint8>(std::min(bits.ReadZeros(), 255U));
    }
    const std::vector<NOodleCodes::NRun> runs = NOodleCodes::ReadRuns(bits, count, std::span(numbers).subspan(count));
    std::vector<NWeight> weights;
    int average = FIRST_AVERAGE;
    unsigned sum = 0;
    for(const NOodleCodes::NRun& run : runs)
    {
        for(unsigned index = 0; index < run.count; index++)
        {
            const unsigned extraBits = numbers[weights.size()] + lowBits;
            if(extraBits > MAX_EXTRA_BITS)
            {
                ThrowDamaged();
            }
            int value = static_cast<int>(bits.Read(extraBits) + (1U << extraBits) - (1U << lowBits));
            const int quarter = average >> 2;
            if(value <= 2 * quarter)
            {
                value = quarter + NOodleCodes::ToSigned(static_cast<unsigned>(value));
            }
            average += std::min(value, 2 * quarter) - quarter;
            const unsigned weight = static_cast<unsigned>(value) + 1;
            sum += weight;
            if(sum > total)
            {
                ThrowDamaged();
            }
            weights.push_back({ static_cast<quint8>(run.first + index), weight });
        }
    }
    if(sum != total)
    {
        ThrowDamaged();
    }
    return weights;
}

// The places of each symbol are spread over four parts of the table. Symbols with a single place come at the end.
std::vector<NOodleStates::NEntry> NOodleStates::MakeTable(const std::vector<NWeight>& weights, unsigned stateBits)
{
    constexpr unsigned PARTS = 4;
    const unsigned total = 1U << stateBits;
    const unsigned rareCount = static_cast<unsigned>(std::ranges::count(weights, 1U, &NWeight::weight));
    const unsigned spreadCount = total - rareCount;
    std::array<unsigned, PARTS> places{};
    for(unsigned part = 1; part < PARTS; part++)
    {
        places[part] = places[part - 1] + spreadCount / PARTS + (spreadCount % PARTS >= part ? 1 : 0);
    }
    std::vector<NEntry> table(total);
    const auto makeEntry = [stateBits, total](quint8 symbol, unsigned state)
    {
        NEntry entry;
        entry.symbol = symbol;
        entry.bits = static_cast<quint8>(stateBits + 1 - static_cast<unsigned>(std::bit_width(state)));
        entry.base = static_cast<quint16>((state << entry.bits) & (total - 1));
        return entry;
    };
    unsigned rarePlace = spreadCount;
    unsigned sum = 0;
    for(const NWeight& item : weights)
    {
        if(item.weight == 1)
        {
            table[rarePlace] = makeEntry(item.symbol, 1);
            rarePlace++;
            continue;
        }
        unsigned state = item.weight;
        for(unsigned part = 0; part < PARTS; part++)
        {
            const unsigned count = (item.weight + ((sum - part - 1) % PARTS)) / PARTS;
            for(unsigned index = 0; index < count; index++)
            {
                table[places[part]] = makeEntry(item.symbol, state);
                places[part]++;
                state++;
            }
        }
        sum += item.weight;
    }
    return table;
}

void NOodleStates::Unpack(std::span<const quint8> packed, std::span<quint8> out)
{
    constexpr unsigned MIN_STATE_BITS = 8;
    constexpr unsigned MAX_SYMBOL = 255;
    NOodleCodes::NBits bits(packed);
    if(out.size() < STATE_COUNT || bits.Read(1) != 0)
    {
        ThrowDamaged();
    }
    const unsigned stateBits = bits.Read(2) + MIN_STATE_BITS;
    const std::vector<NWeight> weights = bits.Read(1) != 0 ? ReadWeights(bits, stateBits) : ReadSparseWeights(bits, stateBits);
    const std::vector<NEntry> table = MakeTable(weights, stateBits);
    NOodleInput input(packed);
    static_cast<void>(input.Take(bits.GetUsedBytes()));
    const std::span<const quint8> data = input.GetRest();

    NStateBits<false> front(data);
    NStateBits<true> back(data);
    std::array<quint32, STATE_COUNT> states{};
    for(size_t index = 0; index < STATE_COUNT; index++)
    {
        states[index] = index % 2 == 0 ? front.Read(stateBits) : back.Read(stateBits);
    }
    const size_t plainSize = out.size() - STATE_COUNT;
    const auto read = [&states, &table](auto& stream, size_t index)
    {
        const NEntry& entry = table[states[index]];
        states[index] = entry.base + stream.Read(entry.bits);
        return entry.symbol;
    };
    size_t position = 0;
    while(plainSize - position >= 2 * STATE_COUNT)
    {
        for(size_t index = 0; index < STATE_COUNT; index++)
        {
            out[position + index] = read(front, index);
        }
        for(size_t index = 0; index < STATE_COUNT; index++)
        {
            out[position + STATE_COUNT + index] = read(back, index);
        }
        position += 2 * STATE_COUNT;
    }
    for(size_t step = 0; position < plainSize; step++, position++)
    {
        out[position] = step < STATE_COUNT ? read(front, step) : read(back, step - STATE_COUNT);
    }
    // The states at the end are the last bytes.
    for(size_t index = 0; index < STATE_COUNT; index++)
    {
        if(states[index] > MAX_SYMBOL)
        {
            ThrowDamaged();
        }
        out[plainSize + index] = static_cast<quint8>(states[index]);
    }
    if(front.GetUsedBytes() + back.GetUsedBytes() != data.size())
    {
        ThrowDamaged();
    }
}

}
