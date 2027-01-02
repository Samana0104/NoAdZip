#include "NLzfseEncoder.h"

#include <QtEndian>

#include "NLazyParser.h"
#include "NLsbBitWriter.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 WINDOW_SIZE = 262139;
constexpr size_t MAX_MATCHES = 10000; // in one block
constexpr size_t MAX_LITERALS = 40000;
constexpr size_t LITERAL_STREAMS = 4;
constexpr quint32 MAX_LITERAL_RUN = 315;
constexpr quint32 MAX_MATCH = 2359;

constexpr size_t LENGTH_SYMBOLS = 20;
constexpr size_t DISTANCE_SYMBOLS = 64;
constexpr size_t LITERAL_SYMBOLS = 256;
constexpr size_t LENGTH_STATES = 64;
constexpr size_t DISTANCE_STATES = 256;
constexpr size_t LITERAL_STATES = 1024;

constexpr std::array<quint8, LENGTH_SYMBOLS> LITERAL_COUNT_BITS{ 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 3, 5, 8 };
constexpr std::array<quint8, LENGTH_SYMBOLS> MATCH_LENGTH_BITS{ 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 3, 5, 8, 11 };
constexpr std::array<quint8, DISTANCE_SYMBOLS> DISTANCE_BITS = []
{
    std::array<quint8, DISTANCE_SYMBOLS> bits{};
    for(size_t index = 0; index < bits.size(); index++)
    {
        bits[index] = static_cast<quint8>(index / 4);
    }
    return bits;
}();

// Literals, and the match behind them
struct NSequence
{
    quint32 literalCount = 0;
    quint32 length = 0;
    quint32 distance = 0; // 0: the last one again
};

// A value is written as a symbol and some extra bits.
struct NCode
{
    quint8 symbol = 0;
    quint32 extra = 0;
};

template <const auto& EXTRA_BITS>
NCode GetCode(const quint32 value)
{
    static constexpr auto BASES = []
    {
        std::array<quint32, EXTRA_BITS.size()> bases{};
        quint32 base = 0;
        for(size_t index = 0; index < bases.size(); index++)
        {
            bases[index] = base;
            base += 1U << EXTRA_BITS[index];
        }
        return bases;
    }();
    const auto next = std::ranges::upper_bound(BASES, value);
    const size_t symbol = static_cast<size_t>(next - BASES.begin()) - 1;
    return { static_cast<quint8>(symbol), value - BASES[symbol] };
}

// The coder for one kind of symbols. It writes them from the last to the first.
template <size_t SYMBOLS, size_t STATES>
class NCoder final
{
public:
    void Count(const quint8 symbol)
    {
        this->counts[symbol]++;
    }

    // Shares out the states by how often the symbols appear.
    void Build()
    {
        const quint64 total = std::accumulate(this->counts.begin(), this->counts.end(), quint64{ 0 });
        if(total == 0)
        {
            return;
        }
        int left = static_cast<int>(STATES);
        for(size_t symbol = 0; symbol < SYMBOLS; symbol++)
        {
            const quint64 share = (this->counts[symbol] * STATES + total / 2) / total;
            this->frequencies[symbol] = static_cast<quint16>(this->counts[symbol] == 0 ? 0 : std::max<quint64>(share, 1));
            left -= this->frequencies[symbol];
        }
        while(left != 0)
        {
            // The rest goes to or comes from the largest one, where it changes the least.
            const auto largest = std::ranges::max_element(this->frequencies);
            const int change = left > 0 ? left : std::max(left, -std::max(1, *largest / 4));
            *largest = static_cast<quint16>(*largest + change);
            left -= change;
        }
        int offset = 0;
        for(size_t symbol = 0; symbol < SYMBOLS; symbol++)
        {
            const int frequency = this->frequencies[symbol];
            if(frequency == 0)
            {
                continue;
            }
            constexpr int ALL = static_cast<int>(STATES);
            const int bits = std::countl_zero(static_cast<quint32>(frequency)) - std::countl_zero(static_cast<quint32>(STATES));
            NSymbol& item = this->symbols[symbol];
            item.bits = static_cast<unsigned>(bits);
            item.longStart = (frequency << bits) - ALL;
            item.longOffset = offset - frequency + (ALL >> bits);
            item.shortOffset = bits > 0 ? offset - frequency + (ALL >> (bits - 1)) : 0;
            offset += frequency;
        }
    }

    void Write(NLsbBitWriter& writer, int& state, const quint8 symbol) const
    {
        const NSymbol& item = this->symbols[symbol];
        const bool isLong = state >= item.longStart;
        const unsigned bits = isLong ? item.bits : item.bits - 1;
        writer.Write(static_cast<quint32>(state) & ((1U << bits) - 1), bits);
        state = (isLong ? item.longOffset : item.shortOffset) + (state >> bits);
    }

    [[nodiscard]] const std::array<quint16, SYMBOLS>& GetFrequencies() const
    {
        return this->frequencies;
    }

private:
    struct NSymbol
    {
        unsigned bits = 0;
        int longStart = 0; // States from here on write all bits, and the others one less.
        int longOffset = 0;
        int shortOffset = 0;
    };

    std::array<quint64, SYMBOLS> counts{};
    std::array<quint16, SYMBOLS> frequencies{};
    std::array<NSymbol, SYMBOLS> symbols{};
};

// Small numbers have short codes.
void WriteFrequency(NLsbBitWriter& writer, const quint32 value)
{
    struct NShortCode
    {
        quint8 code;
        quint8 bits;
    };
    constexpr std::array<NShortCode, 8> SHORT_CODES{ { { 0, 2 }, { 2, 2 }, { 1, 3 }, { 5, 3 }, { 3, 5 }, { 11, 5 }, { 19, 5 }, { 27, 5 } } };
    constexpr quint32 LONG_START = 24;
    if(value < SHORT_CODES.size())
    {
        writer.Write(SHORT_CODES[value].code, SHORT_CODES[value].bits);
    }
    else if(value < LONG_START)
    {
        writer.Write(0x7 | (value - static_cast<quint32>(SHORT_CODES.size())) << 4, 8);
    }
    else
    {
        writer.Write(0xF | (value - LONG_START) << 4, 14);
    }
}

// Collects literals and matches, and writes a block when it is full.
class NLzfsePacker final
{
public:
    explicit NLzfsePacker(std::span<const quint8> data)
        : data(data)
    {
    }

    [[nodiscard]] std::vector<quint8> Pack(const size_t start, const NPackLevel level)
    {
        this->blockStart = start;
        this->pos = start;
        const auto useLiteral = [this]([[maybe_unused]] const size_t place)
        {
            this->literalCount++;
            if(this->literalCount == MAX_LITERAL_RUN)
            {
                Add(0, 1);
            }
        };
        const auto useMatch = [this](const NMatch& match)
        {
            Add(match.length, match.distance);
        };
        NLazyParser::Parse(this->data, start, WINDOW_SIZE, MAX_MATCH, level, useLiteral, useMatch);
        if(this->literalCount > 0)
        {
            Add(0, 1);
        }
        FinishBlock();
        return std::move(this->out);
    }

private:
    void Add(const quint32 length, const quint32 distance)
    {
        this->sequences.push_back({ this->literalCount, length, distance == this->lastDistance ? 0 : distance });
        this->lastDistance = distance;
        const std::span<const quint8> bytes = this->data.subspan(this->pos, this->literalCount);
        this->literals.insert(this->literals.end(), bytes.begin(), bytes.end());
        this->pos += this->literalCount + length;
        this->literalCount = 0;
        if(this->sequences.size() == MAX_MATCHES || this->literals.size() + MAX_LITERAL_RUN + LITERAL_STREAMS > MAX_LITERALS)
        {
            FinishBlock();
        }
    }

    template <typename TNumber>
    void AddLe(const TNumber value)
    {
        std::array<quint8, sizeof(TNumber)> bytes;
        qToLittleEndian(value, bytes.data());
        this->out.insert(this->out.end(), bytes.begin(), bytes.end());
    }

    void AddMark(const QByteArrayView mark)
    {
        this->out.insert(this->out.end(), mark.begin(), mark.end());
    }

    void FinishBlock()
    {
        constexpr quint64 HEADER_SIZE = 32;
        constexpr quint64 NO_UNUSED = 7;
        constexpr size_t MIN_PACKED = 16; // Less is not worth a table.
        const size_t size = this->pos - this->blockStart;
        if(size == 0)
        {
            return;
        }
        this->literals.resize((this->literals.size() + LITERAL_STREAMS - 1) / LITERAL_STREAMS * LITERAL_STREAMS);

        NCoder<LENGTH_SYMBOLS, LENGTH_STATES> counts;
        NCoder<LENGTH_SYMBOLS, LENGTH_STATES> lengths;
        NCoder<DISTANCE_SYMBOLS, DISTANCE_STATES> distances;
        NCoder<LITERAL_SYMBOLS, LITERAL_STATES> bytes;
        for(const NSequence& sequence : this->sequences)
        {
            counts.Count(GetCode<LITERAL_COUNT_BITS>(sequence.literalCount).symbol);
            lengths.Count(GetCode<MATCH_LENGTH_BITS>(sequence.length).symbol);
            distances.Count(GetCode<DISTANCE_BITS>(sequence.distance).symbol);
        }
        for(const quint8 literal : this->literals)
        {
            bytes.Count(literal);
        }
        counts.Build();
        lengths.Build();
        distances.Build();
        bytes.Build();

        NLsbBitWriter literalBits;
        std::array<int, LITERAL_STREAMS> literalStates{};
        for(size_t index = this->literals.size(); index > 0; index--)
        {
            bytes.Write(literalBits, literalStates[(index - 1) % LITERAL_STREAMS], this->literals[index - 1]);
        }
        const quint64 literalUnused = (0 - literalBits.GetBitCount()) % 8;
        literalBits.Align();

        NLsbBitWriter matchBits;
        int countState = 0;
        int lengthState = 0;
        int distanceState = 0;
        for(const NSequence& sequence : this->sequences | std::views::reverse)
        {
            const NCode distance = GetCode<DISTANCE_BITS>(sequence.distance);
            matchBits.Write(distance.extra, DISTANCE_BITS[distance.symbol]);
            distances.Write(matchBits, distanceState, distance.symbol);
            const NCode length = GetCode<MATCH_LENGTH_BITS>(sequence.length);
            matchBits.Write(length.extra, MATCH_LENGTH_BITS[length.symbol]);
            lengths.Write(matchBits, lengthState, length.symbol);
            const NCode count = GetCode<LITERAL_COUNT_BITS>(sequence.literalCount);
            matchBits.Write(count.extra, LITERAL_COUNT_BITS[count.symbol]);
            counts.Write(matchBits, countState, count.symbol);
        }
        const quint64 matchUnused = (0 - matchBits.GetBitCount()) % 8;
        matchBits.Align();

        NLsbBitWriter table;
        const auto writeTable = [&table](const auto& frequencies)
        {
            for(const quint16 frequency : frequencies)
            {
                WriteFrequency(table, frequency);
            }
        };
        writeTable(counts.GetFrequencies());
        writeTable(lengths.GetFrequencies());
        writeTable(distances.GetFrequencies());
        writeTable(bytes.GetFrequencies());
        table.Align();

        const std::vector<quint8>& literalData = literalBits.GetBytes();
        const std::vector<quint8>& matchData = matchBits.GetBytes();
        const quint64 headerSize = HEADER_SIZE + table.GetBytes().size();
        if(size < MIN_PACKED || headerSize + literalData.size() + matchData.size() >= size)
        {
            AddMark("bvx-");
            AddLe(static_cast<quint32>(size));
            const std::span<const quint8> plain = this->data.subspan(this->blockStart, size);
            this->out.insert(this->out.end(), plain.begin(), plain.end());
        }
        else
        {
            AddMark("bvx2");
            AddLe(static_cast<quint32>(size));
            AddLe(static_cast<quint64>(this->literals.size()) | static_cast<quint64>(literalData.size()) << 20 | static_cast<quint64>(this->sequences.size()) << 40 | (NO_UNUSED - literalUnused) << 60);
            quint64 states = static_cast<quint64>(matchData.size()) << 40 | (NO_UNUSED - matchUnused) << 60;
            for(size_t stream = 0; stream < LITERAL_STREAMS; stream++)
            {
                states |= static_cast<quint64>(literalStates[stream]) << (10 * stream);
            }
            AddLe(states);
            AddLe(headerSize | static_cast<quint64>(countState) << 32 | static_cast<quint64>(lengthState) << 42 | static_cast<quint64>(distanceState) << 52);
            this->out.insert(this->out.end(), table.GetBytes().begin(), table.GetBytes().end());
            this->out.insert(this->out.end(), literalData.begin(), literalData.end());
            this->out.insert(this->out.end(), matchData.begin(), matchData.end());
        }
        this->sequences.clear();
        this->literals.clear();
        this->lastDistance = 0;
        this->blockStart = this->pos;
    }

    std::span<const quint8> data;
    size_t blockStart = 0;
    size_t pos = 0;           // behind the last sequence
    quint32 literalCount = 0; // since then
    quint32 lastDistance = 0;
    std::vector<NSequence> sequences;
    std::vector<quint8> literals;
    std::vector<quint8> out;
};

}

NLzfseEncoder::NLzfseEncoder(const NPackLevel level)
    : level(level)
{
}

size_t NLzfseEncoder::GetBlockSize() const
{
    return 2 * 1024 * 1024;
}

size_t NLzfseEncoder::GetHistorySize() const
{
    return WINDOW_SIZE;
}

void NLzfseEncoder::Finish(NByteSink& sink)
{
    sink.Write(QByteArrayLiteral("bvx$"));
}

NOrderedPool::NStep NLzfseEncoder::Encode(std::span<const quint8> data, const size_t historySize, [[maybe_unused]] const bool isLast, NByteSink& sink)
{
    std::vector<quint8> packed = NLzfsePacker(data).Pack(historySize, this->level);
    Advance(data.size() - historySize);
    return [packed = std::move(packed), &sink]
    {
        sink.Write(packed);
    };
}

}
