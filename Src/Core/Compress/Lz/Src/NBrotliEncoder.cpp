#include "NBrotliEncoder.h"

#include "NBrotliTables.h"
#include "NHuffmanLengths.h"
#include "NLsbBitWriter.h"
#include "NMatchFinder.h"
#include "NVectorSink.h"

namespace NoAdZip
{

namespace
{

constexpr unsigned WINDOW_BITS = 22;
constexpr size_t WINDOW_SIZE = (size_t{ 1 } << WINDOW_BITS) - 16;
constexpr size_t BLOCK_SIZE = 8 * 1024 * 1024; // for one thread
constexpr size_t PART_SIZE = 256 * 1024;       // with codes of its own
constexpr size_t DISTANCE_SYMBOLS = 64;
constexpr unsigned MAX_CODE_BITS = 15;
constexpr size_t MAX_TREES = 32; // for literals

struct NCommand
{
    quint32 literalCount = 0;
    quint32 copyLength = 2; // also for the last one, which has no copy
    quint32 distance = 0;   // 0: nothing to copy
    quint16 symbol = 0;
    quint16 distanceSymbol = 0;
};

// The index of the range with the value
template <size_t SIZE>
[[nodiscard]] size_t FindRange(const std::array<NBrotliRange, SIZE>& ranges, const quint32 value)
{
    const auto next = std::ranges::upper_bound(ranges, value, {}, &NBrotliRange::base);
    return static_cast<size_t>(next - ranges.begin()) - 1;
}

// A code of up to 704 symbols, and how it is written in front of the data
template <size_t SYMBOLS>
class NCode final
{
public:
    std::array<quint32, SYMBOLS> counts{};

    void Make(NLsbBitWriter& writer, const size_t symbolCount = SYMBOLS)
    {
        const std::span<const quint32> used = std::span(this->counts).first(symbolCount);
        std::vector<size_t> symbols;
        for(size_t symbol = 0; symbol < symbolCount; symbol++)
        {
            if(used[symbol] > 0)
            {
                symbols.push_back(symbol);
            }
        }
        if(symbols.empty())
        {
            symbols.push_back(0);
        }
        this->lengths.fill(0);
        if(symbols.size() > 1)
        {
            NHuffmanLengths::Make(used, MAX_CODE_BITS, std::span(this->lengths).first(symbolCount));
            NHuffmanLengths::MakeReversedCodes(this->lengths, this->codes);
        }
        constexpr size_t MAX_SIMPLE = 4;
        if(symbols.size() <= MAX_SIMPLE)
        {
            WriteSimple(writer, symbols, static_cast<unsigned>(std::bit_width(symbolCount - 1)));
        }
        else
        {
            WriteLengths(writer, symbolCount);
        }
    }

    void Write(NLsbBitWriter& writer, const size_t symbol) const
    {
        writer.Write(this->codes[symbol], this->lengths[symbol]);
    }

private:
    void WriteSimple(NLsbBitWriter& writer, std::vector<size_t>& symbols, const unsigned symbolBits) const
    {
        constexpr quint32 SIMPLE = 1;
        std::ranges::stable_sort(symbols, {}, [this](const size_t symbol)
                                 {
                                     return this->lengths[symbol];
                                 });
        writer.Write(SIMPLE, 2);
        writer.Write(static_cast<quint32>(symbols.size() - 1), 2);
        for(const size_t symbol : symbols)
        {
            writer.Write(static_cast<quint32>(symbol), symbolBits);
        }
        if(symbols.size() == 4)
        {
            writer.Write(this->lengths[symbols.front()] == 1 ? 1 : 0, 1);
        }
    }

    struct NStep
    {
        quint8 symbol;
        quint8 extra;
    };

    // Repeat codes in a row multiply, so a long run is written like a number.
    static void AddRepeat(std::vector<NStep>& steps, const quint8 symbol, const unsigned extraBits, size_t count)
    {
        constexpr size_t MIN_REPEAT = 3;
        const auto first = static_cast<ptrdiff_t>(steps.size());
        count -= MIN_REPEAT;
        while(true)
        {
            steps.push_back({ symbol, static_cast<quint8>(count & ((1U << extraBits) - 1)) });
            count >>= extraBits;
            if(count == 0)
            {
                break;
            }
            count--;
        }
        std::reverse(steps.begin() + first, steps.end());
    }

    void WriteLengths(NLsbBitWriter& writer, size_t symbolCount) const
    {
        constexpr size_t MIN_REPEAT = 3;
        constexpr quint8 FIRST_LENGTH = 8; // what a repeat means at the start
        while(this->lengths[symbolCount - 1] == 0)
        {
            symbolCount--; // The reader sees that the code is complete.
        }
        std::vector<NStep> steps;
        quint8 last = FIRST_LENGTH;
        for(size_t pos = 0; pos < symbolCount;)
        {
            const quint8 length = this->lengths[pos];
            size_t count = 1;
            while(pos + count < symbolCount && this->lengths[pos + count] == length)
            {
                count++;
            }
            pos += count;
            if(length != 0 && length != last)
            {
                steps.push_back({ length, 0 });
                last = length;
                count--;
            }
            if(count >= MIN_REPEAT)
            {
                AddRepeat(steps, length == 0 ? BROTLI_REPEAT_ZERO : BROTLI_REPEAT_LAST, length == 0 ? 3 : 2, count);
                count = 0;
            }
            steps.insert(steps.end(), count, { length, 0 });
        }

        constexpr unsigned MAX_PRE_BITS = 5;
        constexpr size_t PRE_SYMBOLS = BROTLI_ORDER.size();
        std::array<quint32, PRE_SYMBOLS> preCounts{};
        for(const NStep& step : steps)
        {
            preCounts[step.symbol]++;
        }
        std::array<quint8, PRE_SYMBOLS> preLengths{};
        std::array<quint32, PRE_SYMBOLS> preCodes{};
        NHuffmanLengths::Make(preCounts, MAX_PRE_BITS, preLengths);
        NHuffmanLengths::MakeReversedCodes(preLengths, preCodes);
        const bool isSingle = std::ranges::count(preLengths, 0) == static_cast<ptrdiff_t>(PRE_SYMBOLS - 1);

        struct NFixed
        {
            quint8 code;
            quint8 size;
        };
        constexpr std::array<NFixed, MAX_PRE_BITS + 1> FIXED{ { { 0, 2 }, { 7, 4 }, { 3, 3 }, { 2, 2 }, { 1, 2 }, { 15, 4 } } };
        constexpr quint32 FULL_SPACE = 32;
        const auto isZero = [&preLengths](const size_t index)
        {
            return preLengths[BROTLI_ORDER[index]] == 0;
        };
        const size_t skipped = !isZero(0) || !isZero(1) ? 0 : isZero(2) ? 3
                                                                        : 2;
        writer.Write(static_cast<quint32>(skipped), 2);
        quint32 space = 0;
        for(size_t index = skipped; index < PRE_SYMBOLS && space < FULL_SPACE; index++)
        {
            const quint8 length = preLengths[BROTLI_ORDER[index]];
            writer.Write(FIXED[length].code, FIXED[length].size);
            space += length > 0 ? FULL_SPACE >> length : 0;
        }
        for(const NStep& step : steps)
        {
            if(!isSingle)
            {
                writer.Write(preCodes[step.symbol], preLengths[step.symbol]);
            }
            if(step.symbol >= BROTLI_REPEAT_LAST)
            {
                writer.Write(step.extra, step.symbol == BROTLI_REPEAT_ZERO ? 3 : 2);
            }
        }
    }

    std::array<quint8, SYMBOLS> lengths{};
    std::array<quint32, SYMBOLS> codes{};
};

// The last four distances. Those from before the block are not known, and 0 here.
class NRecentDistances final
{
public:
    [[nodiscard]] quint32 GetLast() const
    {
        return this->distances.front();
    }

    // The symbol for a distance
    [[nodiscard]] quint16 Add(const quint32 distance)
    {
        constexpr quint32 MAX_CHANGE = 3;
        constexpr size_t CHANGED_COUNT = 2;
        quint16 symbol = 0;
        const auto same = std::ranges::find(this->distances, distance);
        if(same != this->distances.end())
        {
            symbol = static_cast<quint16>(same - this->distances.begin());
        }
        else
        {
            symbol = GetFarSymbol(distance);
            for(size_t index = CHANGED_COUNT; index-- > 0;)
            {
                const quint32 base = this->distances[index];
                const quint32 change = base > distance ? base - distance : distance - base;
                if(base != 0 && change <= MAX_CHANGE)
                {
                    symbol = static_cast<quint16>(this->distances.size() + index * MAX_CHANGE * 2 + (change - 1) * 2 + (base > distance ? 0 : 1));
                }
            }
        }
        if(symbol != 0)
        {
            std::ranges::copy_backward(std::span(this->distances).first(this->distances.size() - 1), this->distances.end());
            this->distances.front() = distance;
        }
        return symbol;
    }

    [[nodiscard]] static unsigned GetExtraBits(const quint32 distance)
    {
        constexpr quint32 OFFSET = 3;
        return static_cast<unsigned>(std::bit_width(distance + OFFSET)) - 2;
    }

    [[nodiscard]] static quint32 GetExtra(const quint32 distance)
    {
        constexpr quint32 OFFSET = 3;
        return (distance + OFFSET) & ((1U << GetExtraBits(distance)) - 1);
    }

private:
    [[nodiscard]] static quint16 GetFarSymbol(const quint32 distance)
    {
        constexpr quint32 OFFSET = 3;
        const unsigned extraBits = GetExtraBits(distance);
        return static_cast<quint16>(BROTLI_NEAR_DISTANCES + 2 * (extraBits - 1) + (((distance + OFFSET) >> extraBits) & 1));
    }

    std::array<quint32, 4> distances{};
};

class NBlockPacker final
{
public:
    NBlockPacker(const std::span<const quint8> data, const size_t start, const NPackLevel level)
        : data(data)
        , start(start)
        , level(level)
    {
    }

    [[nodiscard]] std::vector<quint8> Pack()
    {
        FindMatches();
        // An empty part without data. The next one starts at a new byte after it.
        constexpr quint32 NO_DATA = 3;
        this->writer.Write(NO_DATA << 1, 6);
        this->writer.Align();
        return std::move(this->writer.GetBytes());
    }

private:
    // The bits that a match saves, about. Far matches cost more.
    [[nodiscard]] static int GetGain(const quint32 length, const quint32 distance, const bool isLast)
    {
        constexpr int BYTE_GAIN = 27; // five units are a bit
        constexpr int LAST_COST = 15;
        constexpr int BASE_COST = 30;
        constexpr int BIT_COST = 6;
        const int cost = isLast ? LAST_COST : BASE_COST + BIT_COST * static_cast<int>(std::bit_width(distance));
        return static_cast<int>(length) * BYTE_GAIN - cost;
    }

    struct NChoice
    {
        NMatch match;
        int gain = 0;
    };

    template <typename TFinder>
    [[nodiscard]] NChoice FindBest(TFinder& finder, const size_t pos, const size_t partEnd) const
    {
        constexpr size_t MIN_LENGTH = 4;
        const size_t limit = partEnd - pos;
        NChoice best;
        NMatch match = finder.Find(pos, 0);
        match.length = static_cast<quint32>(std::min<size_t>(match.length, limit));
        if(match.length >= MIN_LENGTH)
        {
            best = { match, GetGain(match.length, match.distance, false) };
        }
        const quint32 last = this->recent.GetLast();
        if(last != 0)
        {
            const quint8* const current = this->data.data() + pos;
            const auto length = static_cast<quint32>(NMatchFinder::CountEqual(current, current - last, limit));
            const int gain = GetGain(length, last, true);
            constexpr quint32 MIN_LAST_LENGTH = 3;
            if(length >= MIN_LAST_LENGTH && gain >= best.gain)
            {
                best = { { length, last }, gain };
            }
        }
        best.match.length = best.gain > 0 ? best.match.length : 0;
        return best;
    }

    void FindMatches()
    {
        constexpr quint32 MAX_LENGTH = static_cast<quint32>(PART_SIZE);
        const auto windowSize = static_cast<quint32>(WINDOW_SIZE);
        if(this->level == NPackLevel::BEST)
        {
            NChainFinder finder(this->data, { windowSize, 256, 1024, MAX_LENGTH, false });
            FindMatches(finder);
        }
        else
        {
            constexpr unsigned MAX_ROW_BITS = 16;
            const bool isFast = this->level == NPackLevel::FAST;
            NRowFinder finder(this->data, { windowSize, isFast ? 4U : NRowFinder::ROW_SIZE, isFast ? 32U : 128U, MAX_LENGTH, MAX_ROW_BITS });
            FindMatches(finder);
        }
    }

    template <typename TFinder>
    void FindMatches(TFinder& finder)
    {
        size_t pos = this->start;
        while(pos < this->data.size())
        {
            const size_t partStart = pos;
            const size_t partEnd = std::min(pos + PART_SIZE, this->data.size());
            this->commands.clear();
            const NRecentDistances before = this->recent;
            size_t literalStart = pos;
            while(pos < partEnd)
            {
                NChoice choice = FindBest(finder, pos, partEnd);
                if(choice.match.length == 0)
                {
                    pos++;
                    continue;
                }
                constexpr int WAIT_GAIN = 30; // what a literal more has to save
                while(this->level != NPackLevel::FAST && pos + 1 < partEnd)
                {
                    const NChoice next = FindBest(finder, pos + 1, partEnd);
                    if(next.gain < choice.gain + WAIT_GAIN)
                    {
                        break;
                    }
                    pos++;
                    choice = next;
                }
                AddCommand(pos - literalStart, choice.match);
                pos += choice.match.length;
                literalStart = pos;
            }
            if(literalStart < partEnd)
            {
                AddCommand(partEnd - literalStart, { 2, 0 });
            }
            if(!WritePart(partStart, partEnd))
            {
                this->recent = before;
            }
        }
    }

    void AddCommand(const size_t literalCount, const NMatch& match)
    {
        constexpr quint16 SAME_DISTANCE = 0;
        constexpr size_t GROUP = 8;
        // The cell for each group of eight literal ranges and of eight copy ranges
        constexpr std::array<std::array<quint8, 3>, 3> CELLS{ { { 2, 3, 6 }, { 4, 5, 8 }, { 7, 9, 10 } } };
        NCommand command{ static_cast<quint32>(literalCount), match.length, match.distance, 0, 0 };
        command.distanceSymbol = match.distance != 0 ? this->recent.Add(match.distance) : quint16{ SAME_DISTANCE };
        const size_t literalRange = FindRange(BROTLI_INSERT_RANGES, command.literalCount);
        const size_t copyRange = FindRange(BROTLI_COPY_RANGES, command.copyLength);
        const bool isShort = command.distanceSymbol == SAME_DISTANCE && literalRange < GROUP && copyRange < GROUP * 2;
        const size_t cell = isShort ? copyRange / GROUP : CELLS[literalRange / GROUP][copyRange / GROUP];
        command.symbol = static_cast<quint16>(cell * GROUP * GROUP + literalRange % GROUP * GROUP + copyRange % GROUP);
        this->commands.push_back(command);
    }

    using NLiteralCounts = std::array<quint32, BROTLI_LITERALS>;

    // About how many bits the literals take with a code of their own
    [[nodiscard]] static double Estimate(const NLiteralCounts& counts)
    {
        constexpr double SYMBOL_BITS = 4; // to write the code
        double total = 0;
        double bits = 0;
        for(const quint32 count : counts)
        {
            if(count > 0)
            {
                total += count;
                bits += SYMBOL_BITS - count * std::log2(static_cast<double>(count));
            }
        }
        return total > 0 ? bits + total * std::log2(total) : 0;
    }

    // Puts contexts together that have about the same literals. Returns the number of trees.
    size_t JoinContexts(const std::vector<NLiteralCounts>& counts, std::array<quint8, BROTLI_LITERAL_CONTEXTS>& map) const
    {
        struct NGroup
        {
            NLiteralCounts counts;
            double bits;
            std::vector<size_t> contexts;
        };
        std::vector<NGroup> groups;
        for(size_t context = 0; context < counts.size(); context++)
        {
            const double bits = Estimate(counts[context]);
            if(bits > 0)
            {
                groups.push_back({ counts[context], bits, { context } });
            }
        }
        const auto join = [](const NGroup& first, const NGroup& second)
        {
            NLiteralCounts sum;
            std::ranges::transform(first.counts, second.counts, sum.begin(), std::plus());
            return sum;
        };
        // What it saves to join each pair
        std::vector<std::vector<double>> gains(groups.size(), std::vector<double>(groups.size()));
        const auto setGain = [&](const size_t first, const size_t second)
        {
            gains[second][first] = groups[first].bits + groups[second].bits - Estimate(join(groups[first], groups[second]));
        };
        for(size_t second = 0; second < groups.size(); second++)
        {
            for(size_t first = 0; first < second; first++)
            {
                setGain(first, second);
            }
        }
        std::vector<size_t> left(groups.size());
        std::iota(left.begin(), left.end(), size_t{ 0 });
        while(left.size() > 1)
        {
            double bestGain = left.size() > MAX_TREES ? -std::numeric_limits<double>::infinity() : 0;
            std::pair<size_t, size_t> best{ 0, 0 };
            for(size_t second = 0; second < left.size(); second++)
            {
                for(size_t first = 0; first < second; first++)
                {
                    const double gain = gains[left[second]][left[first]];
                    if(gain > bestGain)
                    {
                        bestGain = gain;
                        best = { first, second };
                    }
                }
            }
            if(best.second == 0)
            {
                break;
            }
            NGroup& target = groups[left[best.first]];
            const NGroup& source = groups[left[best.second]];
            target.counts = join(target, source);
            target.bits = Estimate(target.counts);
            target.contexts.insert(target.contexts.end(), source.contexts.begin(), source.contexts.end());
            left.erase(left.begin() + static_cast<ptrdiff_t>(best.second));
            for(const size_t other : left)
            {
                if(other != left[best.first])
                {
                    setGain(std::min(other, left[best.first]), std::max(other, left[best.first]));
                }
            }
        }
        map.fill(0);
        for(size_t tree = 0; tree < left.size(); tree++)
        {
            for(const size_t context : groups[left[tree]].contexts)
            {
                map[context] = static_cast<quint8>(tree);
            }
        }
        return std::max<size_t>(left.size(), 1);
    }

    [[nodiscard]] size_t GetContext(const size_t pos) const
    {
        const quint8 last = pos > 0 ? this->data[pos - 1] : 0;
        const quint8 second = pos > 1 ? this->data[pos - 2] : 0;
        return BROTLI_LAST_TEXT[last] | BROTLI_SECOND_TEXT[second];
    }

    // Returns false if the part is stored. Then the reader does not see its distances.
    [[nodiscard]] bool WritePart(const size_t partStart, const size_t partEnd)
    {
        constexpr quint32 TEXT_MODE = 2;
        NLsbBitWriter part;
        // One type of blocks for everything, and no direct distances
        part.Write(0, 3);
        part.Write(0, 6);
        part.Write(TEXT_MODE, 2);

        std::vector<NLiteralCounts> counts(BROTLI_LITERAL_CONTEXTS);
        NCode<BROTLI_COMMANDS> commandCode;
        NCode<DISTANCE_SYMBOLS> distanceCode;
        size_t pos = partStart;
        for(const NCommand& command : this->commands)
        {
            for(quint32 index = 0; index < command.literalCount; index++)
            {
                counts[GetContext(pos)][this->data[pos]]++;
                pos++;
            }
            commandCode.counts[command.symbol]++;
            if(HasDistance(command))
            {
                distanceCode.counts[command.distanceSymbol]++;
            }
            pos += command.distance != 0 ? command.copyLength : 0;
        }
        std::array<quint8, BROTLI_LITERAL_CONTEXTS> map{};
        size_t treeCount = 1;
        if(this->level != NPackLevel::FAST)
        {
            treeCount = JoinContexts(counts, map);
        }
        WriteCount(part, treeCount);
        if(treeCount > 1)
        {
            part.Write(0, 1); // no runs
            NCode<BROTLI_LITERAL_CONTEXTS> mapCode;
            for(const quint8 tree : map)
            {
                mapCode.counts[tree]++;
            }
            mapCode.Make(part, treeCount);
            for(const quint8 tree : map)
            {
                mapCode.Write(part, tree);
            }
            part.Write(0, 1); // plain numbers
        }
        WriteCount(part, 1);
        std::vector<NCode<BROTLI_LITERALS>> literalCodes(treeCount);
        for(size_t context = 0; context < BROTLI_LITERAL_CONTEXTS; context++)
        {
            NLiteralCounts& target = literalCodes[map[context]].counts;
            std::ranges::transform(target, counts[context], target.begin(), std::plus());
        }
        for(NCode<BROTLI_LITERALS>& code : literalCodes)
        {
            code.Make(part);
        }
        commandCode.Make(part);
        distanceCode.Make(part);

        pos = partStart;
        for(const NCommand& command : this->commands)
        {
            commandCode.Write(part, command.symbol);
            const NBrotliRange& literalRange = BROTLI_INSERT_RANGES[FindRange(BROTLI_INSERT_RANGES, command.literalCount)];
            const NBrotliRange& copyRange = BROTLI_COPY_RANGES[FindRange(BROTLI_COPY_RANGES, command.copyLength)];
            part.Write(command.literalCount - literalRange.base, literalRange.extraBits);
            part.Write(command.copyLength - copyRange.base, copyRange.extraBits);
            for(quint32 index = 0; index < command.literalCount; index++)
            {
                literalCodes[map[GetContext(pos)]].Write(part, this->data[pos]);
                pos++;
            }
            if(HasDistance(command))
            {
                distanceCode.Write(part, command.distanceSymbol);
                if(command.distanceSymbol >= BROTLI_NEAR_DISTANCES)
                {
                    part.Write(NRecentDistances::GetExtra(command.distance), NRecentDistances::GetExtraBits(command.distance));
                }
            }
            pos += command.distance != 0 ? command.copyLength : 0;
        }

        const quint64 bitCount = part.GetBitCount();
        const size_t size = partEnd - partStart;
        const bool isStored = bitCount / 8 >= size;
        constexpr quint32 HALF_BYTES = 5; // of the size
        this->writer.Write(0, 1);         // not the last part
        const bool isSmall = size <= 0x10000;
        this->writer.Write(isSmall ? 0 : 1, 2);
        this->writer.Write(static_cast<quint32>(size - 1), (isSmall ? HALF_BYTES - 1 : HALF_BYTES) * 4);
        this->writer.Write(isStored ? 1 : 0, 1);
        if(isStored)
        {
            this->writer.Align();
            this->writer.WriteBytes(this->data.subspan(partStart, size));
            return false;
        }
        part.Align();
        quint64 left = bitCount;
        for(const quint8 byte : part.GetBytes())
        {
            const auto count = static_cast<unsigned>(std::min<quint64>(left, 8));
            this->writer.Write(byte, count);
            left -= count;
        }
        return true;
    }

    // Small symbols say that the last distance comes again. A command at the end has none.
    [[nodiscard]] static bool HasDistance(const NCommand& command)
    {
        constexpr quint16 FIRST_WITH_DISTANCE = 128;
        return command.distance != 0 && command.symbol >= FIRST_WITH_DISTANCE;
    }

    static void WriteCount(NLsbBitWriter& writer, const size_t count)
    {
        if(count == 1)
        {
            writer.Write(0, 1);
            return;
        }
        const auto size = static_cast<unsigned>(std::bit_width(count - 1)) - 1;
        writer.Write(1, 1);
        writer.Write(size, 3);
        writer.Write(static_cast<quint32>(count - 1 - (size_t{ 1 } << size)), size);
    }

    std::span<const quint8> data;
    size_t start;
    NPackLevel level;
    NRecentDistances recent;
    std::vector<NCommand> commands;
    NLsbBitWriter writer;
};

}

NBrotliEncoder::NBrotliEncoder(const NPackLevel level)
    : level(level)
{
}

size_t NBrotliEncoder::GetBlockSize() const
{
    return BLOCK_SIZE;
}

size_t NBrotliEncoder::GetHistorySize() const
{
    constexpr size_t FAST_HISTORY = 256 * 1024;
    return this->level == NPackLevel::FAST ? FAST_HISTORY : WINDOW_SIZE;
}

quint64 NBrotliEncoder::GetBlockMemory() const
{
    constexpr quint64 MEMORY = 64 * 1024 * 1024;
    return MEMORY;
}

void NBrotliEncoder::Begin(NByteSink& sink)
{
    // The size of the window, and an empty part so that the next one starts at a new byte
    constexpr quint32 MIN_BITS = 17;
    constexpr quint32 NO_DATA = 3;
    NLsbBitWriter writer;
    writer.Write(1, 1);
    writer.Write(WINDOW_BITS - MIN_BITS, 3);
    writer.Write(NO_DATA << 1, 6);
    writer.Align();
    sink.Write(writer.GetBytes());
}

void NBrotliEncoder::Finish(NByteSink& sink)
{
    constexpr quint8 LAST_AND_EMPTY = 3;
    sink.Write(QByteArray(1, static_cast<char>(LAST_AND_EMPTY)));
}

NOrderedPool::NStep NBrotliEncoder::Encode(const std::span<const quint8> data, const size_t historySize, [[maybe_unused]] const bool isLast, NByteSink& sink)
{
    std::vector<quint8> out;
    if(data.size() > historySize)
    {
        out = NBlockPacker(data, historySize, this->level).Pack();
    }
    Advance(data.size() - historySize);
    return [out = std::move(out), &sink]
    {
        sink.Write(out);
    };
}

std::vector<quint8> NBrotliEncoder::Pack(const std::span<const quint8> data, const NPackLevel level)
{
    NVectorSink sink;
    NBrotliEncoder encoder(level);
    encoder.Begin(sink);
    const NOrderedPool::NStep write = encoder.Encode(data, 0, true, sink);
    write();
    encoder.Finish(sink);
    std::vector<quint8> packed = sink.GetBytes();
    return packed;
}

}
