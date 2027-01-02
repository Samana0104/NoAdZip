#include "NOodleHuffman.h"

namespace NoAdZip
{

namespace
{

constexpr unsigned SYMBOL_COUNT = 256;

// Reads bits from the lowest one of each byte.
template <bool isBackward>
struct NStream
{
    const quint8* next = nullptr; // backward: behind the next byte
    quint64 bits = 0;
    unsigned count = 0;

    // Needs 8 bytes in front of next or behind it. Afterwards there are at least 56 bits.
    void FillFast()
    {
        if constexpr(isBackward)
        {
            this->bits |= qFromBigEndian<quint64>(this->next - sizeof(quint64)) << this->count;
            this->next -= (63 - this->count) / 8;
        }
        else
        {
            this->bits |= qFromLittleEndian<quint64>(this->next) << this->count;
            this->next += (63 - this->count) / 8;
        }
        this->count |= 56;
    }

    // end: where the bytes of the stream end at the latest
    void Fill(const quint8* end)
    {
        while(this->count < 16 && this->next != end)
        {
            if constexpr(isBackward)
            {
                this->next--;
                this->bits |= quint64{ *this->next } << this->count;
            }
            else
            {
                this->bits |= quint64{ *this->next } << this->count;
                this->next++;
            }
            this->count += 8;
        }
    }

    // Goes back over the bytes that were not used.
    [[nodiscard]] const quint8* GetEnd() const
    {
        const unsigned unused = this->count / 8;
        return isBackward ? this->next + unused : this->next - unused;
    }

    template <typename NEntry>
    [[nodiscard]] quint8 Read(const NEntry* table, quint64 mask)
    {
        const NEntry entry = table[this->bits & mask];
        this->bits >>= entry.bits;
        this->count -= entry.bits;
        return entry.symbol;
    }
};

}

void NOodleHuffman::ReadSparseLengths(NOodleCodes::NBits& bits, NSymbols& symbols)
{
    constexpr unsigned MAX_LENGTH_BITS = 4;
    const unsigned count = bits.Read(8);
    if(count == 0)
    {
        ThrowDamaged();
    }
    if(count == 1)
    {
        symbols[0].push_back(static_cast<quint8>(bits.Read(8)));
        return;
    }
    const unsigned lengthBits = bits.Read(3);
    if(lengthBits > MAX_LENGTH_BITS)
    {
        ThrowDamaged();
    }
    for(unsigned index = 0; index < count; index++)
    {
        const quint8 symbol = static_cast<quint8>(bits.Read(8));
        const unsigned length = bits.Read(lengthBits) + 1;
        if(length > MAX_BITS)
        {
            ThrowDamaged();
        }
        symbols[length].push_back(symbol);
    }
}

// Runs of used and unused symbols take turns. Each length is the difference to an average of the ones before.
void NOodleHuffman::ReadOldLengths(NOodleCodes::NBits& bits, NSymbols& symbols)
{
    constexpr unsigned MAX_RUN_ZEROS = 7;
    constexpr int FIRST_AVERAGE = 32; // four times the average
    const unsigned lowBits = bits.Read(2);
    const unsigned maxZeros = 20U >> lowBits;
    bool isSkipped = bits.Read(1) != 0; // starts with a used symbol
    int average = FIRST_AVERAGE;
    unsigned symbol = 0;
    unsigned total = 0;
    const auto readRun = [&bits]
    {
        const unsigned zeros = bits.CountZeros();
        if(zeros > MAX_RUN_ZEROS)
        {
            ThrowDamaged();
        }
        const unsigned count = bits.Read(2 * (zeros + 1)) - 1;
        return count;
    };
    while(symbol < SYMBOL_COUNT)
    {
        if(!isSkipped)
        {
            symbol += readRun();
            if(symbol >= SYMBOL_COUNT)
            {
                break;
            }
        }
        isSkipped = false;
        const unsigned count = readRun();
        if(count > SYMBOL_COUNT - symbol)
        {
            ThrowDamaged();
        }
        total += count;
        for(const unsigned end = symbol + count; symbol < end; symbol++)
        {
            const unsigned zeros = bits.ReadZeros();
            if(zeros > maxZeros)
            {
                ThrowDamaged();
            }
            const int length = NOodleCodes::ToSigned((zeros << lowBits) + bits.Read(lowBits)) + ((average + 2) >> 2);
            if(length < 1 || length > static_cast<int>(MAX_BITS))
            {
                ThrowDamaged();
            }
            average = length + ((3 * average + 2) >> 2);
            symbols[static_cast<size_t>(length)].push_back(static_cast<quint8>(symbol));
        }
    }
    if(symbol != SYMBOL_COUNT || total < 2)
    {
        ThrowDamaged();
    }
}

// The high parts of all lengths come first, then the numbers about the gaps, then the low bits of the lengths.
void NOodleHuffman::ReadLengths(NOodleCodes::NBits& bits, NSymbols& symbols)
{
    constexpr int FIRST_SUM = 30;
    const unsigned lowBits = bits.Read(2);
    const unsigned count = bits.Read(8) + 1;
    const unsigned gapCount = NOodleCodes::ReadGapCount(bits, count);
    std::vector<quint8> numbers(count + gapCount);
    for(quint8& number : numbers)
    {
        number = static_cast<quint8>(std::min(bits.ReadZeros(), SYMBOL_COUNT - 1));
    }
    std::vector<quint8> lengths(count);
    int sum = FIRST_SUM;
    for(unsigned index = 0; index < count; index++)
    {
        const int change = NOodleCodes::ToSigned((unsigned{ numbers[index] } << lowBits) + bits.Read(lowBits));
        const int length = change + (sum >> 2) + 1;
        if(length < 1 || length > static_cast<int>(MAX_BITS))
        {
            ThrowDamaged();
        }
        lengths[index] = static_cast<quint8>(length);
        sum += change;
    }
    const std::vector<NOodleCodes::NRun> runs = NOodleCodes::ReadRuns(bits, count, std::span(numbers).subspan(count));
    size_t position = 0;
    for(const NOodleCodes::NRun& run : runs)
    {
        for(unsigned index = 0; index < run.count; index++)
        {
            symbols[lengths[position]].push_back(static_cast<quint8>(run.first + index));
            position++;
        }
    }
}

NOodleHuffman::NTable NOodleHuffman::MakeTable(const NSymbols& symbols)
{
    NTable table;
    quint32 code = 0; // with MAX_BITS bits
    for(unsigned length = 1; length <= MAX_BITS; length++)
    {
        const quint32 step = 1U << (MAX_BITS - length);
        for(const quint8 symbol : symbols[length])
        {
            if(code + step > TABLE_SIZE)
            {
                ThrowDamaged();
            }
            quint32 reversed = 0;
            for(unsigned bit = 0; bit < length; bit++)
            {
                reversed |= (code >> (MAX_BITS - 1 - bit) & 1) << bit;
            }
            for(size_t index = reversed; index < TABLE_SIZE; index += size_t{ 1 } << length)
            {
                table[index] = { symbol, static_cast<quint8>(length) };
            }
            code += step;
        }
    }
    if(code != TABLE_SIZE)
    {
        ThrowDamaged();
    }
    return table;
}

// One stream starts in front, one in the middle, and one runs from the end towards the middle.
void NOodleHuffman::Decode(const NTable& table, std::span<const quint8> packed, std::span<quint8> out)
{
    constexpr size_t STREAMS = 3;
    constexpr size_t ROUNDS = 56 / MAX_BITS;
    constexpr quint64 MASK = TABLE_SIZE - 1;
    NOodleInput input(packed);
    const size_t frontSize = input.ReadLe(2);
    const std::span<const quint8> data = input.GetRest();
    if(frontSize > data.size())
    {
        ThrowDamaged();
    }
    const quint8* const start = data.data();
    const quint8* const end = start + data.size();
    const quint8* const middle = start + frontSize;
    NStream<false> front{ start };
    NStream<false> second{ middle };
    NStream<true> back{ end };
    quint8* target = out.data();
    quint8* const targetEnd = target + out.size();
    while(static_cast<size_t>(targetEnd - target) >= STREAMS * ROUNDS && static_cast<size_t>(end - front.next) >= sizeof(quint64) && static_cast<size_t>(end - second.next) >= sizeof(quint64) &&
          static_cast<size_t>(back.next - start) >= sizeof(quint64))
    {
        front.FillFast();
        second.FillFast();
        back.FillFast();
        for(size_t round = 0; round < ROUNDS; round++)
        {
            target[0] = front.Read(table.data(), MASK);
            target[1] = back.Read(table.data(), MASK);
            target[2] = second.Read(table.data(), MASK);
            target += STREAMS;
        }
    }
    // The streams could only run into each other in damaged data. This is found at the end.
    const size_t left = static_cast<size_t>(targetEnd - target);
    for(size_t index = 0; index < left; index++)
    {
        const auto read = [&table, target, index]<bool isBackward>(NStream<isBackward>& stream, const quint8* streamEnd)
        {
            stream.Fill(streamEnd);
            if(table[stream.bits & MASK].bits > stream.count)
            {
                ThrowDamaged();
            }
            target[index] = stream.Read(table.data(), MASK);
        };
        switch(index % STREAMS)
        {
        case 0:
            read(front, end);
            break;
        case 1:
            read(back, start);
            break;
        default:
            read(second, end);
            break;
        }
    }
    if(front.GetEnd() != middle || second.GetEnd() != back.GetEnd())
    {
        ThrowDamaged();
    }
}

void NOodleHuffman::Unpack(std::span<const quint8> packed, std::span<quint8> out, bool isSplit)
{
    NOodleCodes::NBits bits(packed);
    NSymbols symbols;
    if(bits.Read(1) != 0)
    {
        if(bits.Read(1) != 0)
        {
            ThrowDamaged();
        }
        ReadLengths(bits, symbols);
    }
    else if(bits.Read(1) != 0)
    {
        ReadOldLengths(bits, symbols);
    }
    else
    {
        ReadSparseLengths(bits, symbols);
    }
    NOodleInput input(packed);
    static_cast<void>(input.Take(bits.GetUsedBytes()));
    if(!symbols[0].empty())
    {
        std::ranges::fill(out, symbols[0].front());
        return;
    }
    const NTable table = MakeTable(symbols);
    if(!isSplit)
    {
        Decode(table, input.GetRest(), out);
        return;
    }
    const size_t half = (out.size() + 1) / 2;
    const size_t firstSize = input.ReadLe(3);
    Decode(table, input.Take(firstSize), out.first(half));
    Decode(table, input.GetRest(), out.subspan(half));
}

}
