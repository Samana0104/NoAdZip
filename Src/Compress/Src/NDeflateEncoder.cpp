#include "NDeflateEncoder.h"

#include <QtEndian>

#include "NCrc32.h"
#include "NHuffmanLengths.h"
#include "NMatchFinder.h"

namespace NoAdZip
{

namespace
{

constexpr size_t WINDOW_SIZE = 32 * 1024;
constexpr quint32 MIN_MATCH = 3;
constexpr quint32 MAX_MATCH = 258;
constexpr size_t LITERAL_SYMBOLS = 286;
constexpr size_t DISTANCE_SYMBOLS = 30;
constexpr size_t FIXED_LITERAL_SYMBOLS = 288;
constexpr size_t PRE_SYMBOLS = 19;
constexpr quint32 END_OF_BLOCK = 256;
constexpr quint32 FIRST_LENGTH_SYMBOL = 257;
constexpr size_t LENGTH_CODES = 29;
constexpr unsigned MAX_CODE_BITS = 15;
constexpr unsigned MAX_PRE_BITS = 7;
constexpr size_t MAX_STORED_SIZE = 0xFFFF;
constexpr quint32 BLOCK_STORED = 0;
constexpr quint32 BLOCK_FIXED = 1;
constexpr quint32 BLOCK_DYNAMIC = 2;
constexpr std::array<quint8, PRE_SYMBOLS> PRE_ORDER{ 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };

constexpr std::array<quint8, LENGTH_CODES> LENGTH_EXTRA{ 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };

constexpr std::array<quint16, LENGTH_CODES> MakeLengthBases()
{
    std::array<quint16, LENGTH_CODES> bases{};
    quint32 base = MIN_MATCH;
    for(size_t code = 0; code < LENGTH_CODES; code++)
    {
        bases[code] = static_cast<quint16>(base);
        base += 1U << LENGTH_EXTRA[code];
    }
    bases[LENGTH_CODES - 1] = MAX_MATCH; // the longest match has a code of its own
    return bases;
}

constexpr std::array<quint16, LENGTH_CODES> LENGTH_BASES = MakeLengthBases();

constexpr std::array<quint8, MAX_MATCH + 1> MakeLengthCodes()
{
    std::array<quint8, MAX_MATCH + 1> codes{};
    for(size_t code = 0; code < LENGTH_CODES; code++)
    {
        for(quint32 length = LENGTH_BASES[code]; length < LENGTH_BASES[code] + (1U << LENGTH_EXTRA[code]) && length <= MAX_MATCH; length++)
        {
            codes[length] = static_cast<quint8>(code);
        }
    }
    return codes;
}

constexpr std::array<quint8, MAX_MATCH + 1> LENGTH_CODE_OF = MakeLengthCodes();

struct NDistanceCode
{
    quint32 code;
    unsigned extraBits;
    quint32 extra;
};

[[gnu::always_inline]] inline NDistanceCode GetDistanceCode(quint32 distance)
{
    const quint32 value = distance - 1;
    NDistanceCode result{ value, 0, 0 };
    if(value >= 4)
    {
        const unsigned extraBits = static_cast<unsigned>(std::bit_width(value)) - 2;
        result = { extraBits * 2 + (value >> extraBits), extraBits, value & ((1U << extraBits) - 1) };
    }
    return result;
}

// A literal if distance is 0. Then length holds the byte.
struct NToken
{
    quint16 length;
    quint16 distance;
};

struct NCounts
{
    std::array<quint32, LITERAL_SYMBOLS> literals{};
    std::array<quint32, DISTANCE_SYMBOLS> distances{};
    size_t size = 0; // original bytes

    void Add(const NToken& token)
    {
        if(token.distance == 0)
        {
            this->literals[token.length]++;
            this->size++;
        }
        else
        {
            this->literals[FIRST_LENGTH_SYMBOL + LENGTH_CODE_OF[token.length]]++;
            this->distances[GetDistanceCode(token.distance).code]++;
            this->size += token.length;
        }
    }

    void Add(const NCounts& other)
    {
        for(size_t symbol = 0; symbol < LITERAL_SYMBOLS; symbol++)
        {
            this->literals[symbol] += other.literals[symbol];
        }
        for(size_t symbol = 0; symbol < DISTANCE_SYMBOLS; symbol++)
        {
            this->distances[symbol] += other.distances[symbol];
        }
        this->size += other.size;
    }

    // About how many bits the block takes, with its header
    [[nodiscard]] double Estimate() const
    {
        constexpr double SYMBOL_BITS = 3.5; // for the code length of a symbol in the header
        const auto addTable = [](const auto& counts)
        {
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
            if(total > 0)
            {
                bits += total * std::log2(total);
            }
            return bits;
        };
        const double estimate = addTable(this->literals) + addTable(this->distances);
        return estimate;
    }
};

struct NCodes
{
    std::array<quint8, FIXED_LITERAL_SYMBOLS> literalLengths{};
    std::array<quint8, DISTANCE_SYMBOLS> distanceLengths{};
    std::array<quint32, FIXED_LITERAL_SYMBOLS> literalCodes{};
    std::array<quint32, DISTANCE_SYMBOLS> distanceCodes{};

    void MakeCodes()
    {
        NHuffmanLengths::MakeReversedCodes(this->literalLengths, this->literalCodes);
        NHuffmanLengths::MakeReversedCodes(this->distanceLengths, this->distanceCodes);
    }

    // Bits for the symbols, with the extra bits of matches
    [[nodiscard]] quint64 GetSize(const NCounts& counts) const
    {
        quint64 bits = 0;
        for(size_t symbol = 0; symbol < LITERAL_SYMBOLS; symbol++)
        {
            const unsigned extra = symbol >= FIRST_LENGTH_SYMBOL ? LENGTH_EXTRA[symbol - FIRST_LENGTH_SYMBOL] : 0;
            bits += static_cast<quint64>(counts.literals[symbol]) * (this->literalLengths[symbol] + extra);
        }
        for(size_t symbol = 0; symbol < DISTANCE_SYMBOLS; symbol++)
        {
            const size_t extra = symbol < 4 ? 0 : symbol / 2 - 1;
            bits += static_cast<quint64>(counts.distances[symbol]) * (this->distanceLengths[symbol] + extra);
        }
        return bits;
    }
};

NCodes MakeFixedCodes()
{
    NCodes codes;
    for(size_t symbol = 0; symbol < FIXED_LITERAL_SYMBOLS; symbol++)
    {
        codes.literalLengths[symbol] = symbol < 144 ? 8 : symbol < 256 ? 9
                                                      : symbol < 280   ? 7
                                                                       : 8;
    }
    codes.distanceLengths.fill(5);
    codes.MakeCodes();
    return codes;
}

NCodes MakeCodesFor(NCounts counts)
{
    counts.literals[END_OF_BLOCK] = 1;
    NCodes codes;
    NHuffmanLengths::Make(counts.literals, MAX_CODE_BITS, std::span(codes.literalLengths).first(LITERAL_SYMBOLS));
    NHuffmanLengths::Make(counts.distances, MAX_CODE_BITS, codes.distanceLengths);
    return codes;
}

// The code lengths of a dynamic block, packed with run lengths and a small code of their own
struct NCodeHeader
{
    struct NItem
    {
        quint8 symbol;
        quint8 extraBits;
        quint8 extra;
    };

    explicit NCodeHeader(const NCodes& codes)
    {
        this->literalCount = LITERAL_SYMBOLS;
        while(this->literalCount > FIRST_LENGTH_SYMBOL && codes.literalLengths[this->literalCount - 1] == 0)
        {
            this->literalCount--;
        }
        this->distanceCount = DISTANCE_SYMBOLS;
        while(this->distanceCount > 1 && codes.distanceLengths[this->distanceCount - 1] == 0)
        {
            this->distanceCount--;
        }
        std::array<quint8, LITERAL_SYMBOLS + DISTANCE_SYMBOLS> lengths;
        std::copy_n(codes.literalLengths.begin(), this->literalCount, lengths.begin());
        std::copy_n(codes.distanceLengths.begin(), this->distanceCount, lengths.begin() + static_cast<ptrdiff_t>(this->literalCount));
        PackRuns(std::span(lengths).first(this->literalCount + this->distanceCount));

        std::array<quint32, PRE_SYMBOLS> counts{};
        for(const NItem& item : this->items)
        {
            counts[item.symbol]++;
        }
        NHuffmanLengths::Make(counts, MAX_PRE_BITS, this->preLengths);
        this->preCount = PRE_SYMBOLS;
        while(this->preCount > 4 && this->preLengths[PRE_ORDER[this->preCount - 1]] == 0)
        {
            this->preCount--;
        }
        this->bitCount = 5 + 5 + 4 + this->preCount * 3;
        for(const NItem& item : this->items)
        {
            this->bitCount += this->preLengths[item.symbol] + item.extraBits;
        }
    }

    void Write(NLsbBitWriter& writer) const
    {
        writer.Write(static_cast<quint32>(this->literalCount - FIRST_LENGTH_SYMBOL), 5);
        writer.Write(static_cast<quint32>(this->distanceCount - 1), 5);
        writer.Write(static_cast<quint32>(this->preCount - 4), 4);
        for(size_t index = 0; index < this->preCount; index++)
        {
            writer.Write(this->preLengths[PRE_ORDER[index]], 3);
        }
        std::array<quint32, PRE_SYMBOLS> codes{};
        NHuffmanLengths::MakeReversedCodes(this->preLengths, codes);
        for(const NItem& item : this->items)
        {
            writer.Write(codes[item.symbol], this->preLengths[item.symbol]);
            writer.Write(item.extra, item.extraBits);
        }
    }

    size_t bitCount = 0;

private:
    static constexpr quint8 REPEAT_PREVIOUS = 16;  // 3 to 6 times
    static constexpr quint8 REPEAT_ZERO = 17;      // 3 to 10 times
    static constexpr quint8 REPEAT_ZERO_LONG = 18; // 11 to 138 times

    void PackRuns(std::span<const quint8> lengths)
    {
        size_t pos = 0;
        while(pos < lengths.size())
        {
            const quint8 value = lengths[pos];
            size_t run = 1;
            while(pos + run < lengths.size() && lengths[pos + run] == value)
            {
                run++;
            }
            pos += run;
            if(value == 0)
            {
                while(run >= 11)
                {
                    const size_t count = std::min<size_t>(run, 138);
                    this->items.push_back({ REPEAT_ZERO_LONG, 7, static_cast<quint8>(count - 11) });
                    run -= count;
                }
                if(run >= 3)
                {
                    this->items.push_back({ REPEAT_ZERO, 3, static_cast<quint8>(run - 3) });
                    run = 0;
                }
            }
            else
            {
                this->items.push_back({ value, 0, 0 });
                run--;
                while(run >= 3)
                {
                    const size_t count = std::min<size_t>(run, 6);
                    this->items.push_back({ REPEAT_PREVIOUS, 2, static_cast<quint8>(count - 3) });
                    run -= count;
                }
            }
            for(; run > 0; run--)
            {
                this->items.push_back({ value, 0, 0 });
            }
        }
    }

    std::vector<NItem> items;
    std::array<quint8, PRE_SYMBOLS> preLengths{};
    size_t literalCount = 0;
    size_t distanceCount = 0;
    size_t preCount = 0;
};

// Compresses one block of a stream.
class NDeflatePacker final
{
public:
    NDeflatePacker(std::span<const quint8> data, size_t historySize)
        : data(data)
        , historySize(historySize)
    {
    }

    [[nodiscard]] std::vector<quint8> Pack(NPackLevel level, bool isLast)
    {
        this->writer.GetBytes().reserve((this->data.size() - this->historySize) / 2);
        if(this->data.size() > this->historySize)
        {
            if(level == NPackLevel::BEST)
            {
                ParseBest();
            }
            else
            {
                ParseLazy(level);
            }
            WriteBlocks(isLast);
        }
        else if(isLast)
        {
            // An empty block with fixed codes
            this->writer.Write(1 | (BLOCK_FIXED << 1), 3);
            this->writer.Write(0, 7);
        }
        if(!isLast)
        {
            // An empty stored block ends at a whole byte.
            this->writer.Write(BLOCK_STORED, 3);
            this->writer.Align();
            this->writer.Write(0xFFFF0000, 32);
        }
        this->writer.Align();
        return std::move(this->writer.GetBytes());
    }

private:
    static constexpr size_t PART_TOKENS = 4096; // the smallest block that gets codes of its own
    static constexpr size_t MAX_BLOCK_TOKENS = 128 * 1024;

    void ParseLazy(NPackLevel level)
    {
        const bool isFast = level == NPackLevel::FAST;
        const NChainFinder::NSettings settings{ WINDOW_SIZE, isFast ? 6U : 48U, isFast ? 32U : 160U, MAX_MATCH, true };
        NChainFinder finder(this->data, settings);
        this->tokens.reserve((this->data.size() - this->historySize) / 4);

        // Accepts a match one byte later only if it saves enough. Far matches cost more bits.
        const auto isBetter = [](const NMatch& next, const NMatch& match)
        {
            const int gain = 4 * (static_cast<int>(next.length) - static_cast<int>(match.length)) + static_cast<int>(std::bit_width(match.distance)) - static_cast<int>(std::bit_width(next.distance));
            return gain > 2;
        };

        size_t pos = this->historySize;
        while(pos < this->data.size())
        {
            NMatch match = finder.Find(pos, MIN_MATCH - 1);
            while(match.length > 0 && match.length < settings.niceLength && pos + 1 < this->data.size())
            {
                const NMatch next = finder.Find(pos + 1, isFast ? match.length : match.length - 1);
                if(next.length == 0 || !isBetter(next, match))
                {
                    break;
                }
                AddLiteral(pos);
                pos++;
                match = next;
            }
            if(match.length == 0)
            {
                AddLiteral(pos);
                pos++;
            }
            else
            {
                this->tokens.push_back({ static_cast<quint16>(match.length), static_cast<quint16>(match.distance) });
                pos += match.length;
            }
        }
    }

    void AddLiteral(size_t pos)
    {
        this->tokens.push_back({ this->data[pos], 0 });
    }

    // Finds the cheapest way through the data, with the costs that the previous attempt led to.
    void ParseBest()
    {
        constexpr int ATTEMPTS = 3;
        constexpr quint32 DEPTH = 160;
        constexpr quint32 LONG_MATCH = 128; // do not look for matches inside of these

        const size_t size = this->data.size() - this->historySize;
        std::vector<NMatch> matches;
        std::vector<quint32> matchEnds(size); // where the matches of a position end in the list
        matches.reserve(size * 2);
        NTreeFinder finder(this->data, { WINDOW_SIZE, DEPTH, MAX_MATCH, MIN_MATCH });
        finder.Skip(this->historySize);
        std::array<NMatch, MAX_MATCH> found;
        for(size_t pos = 0; pos < size; pos++)
        {
            const size_t count = finder.Find(found.data());
            matches.insert(matches.end(), found.begin(), found.begin() + static_cast<ptrdiff_t>(count));
            matchEnds[pos] = static_cast<quint32>(matches.size());
            if(count > 0 && found[count - 1].length >= LONG_MATCH)
            {
                const size_t skipCount = found[count - 1].length - 1;
                finder.Skip(skipCount);
                std::fill_n(matchEnds.begin() + static_cast<ptrdiff_t>(pos) + 1, skipCount, static_cast<quint32>(matches.size()));
                pos += skipCount;
            }
        }

        NCosts costs;
        costs.SetDefault();
        FindCheapest(matches, matchEnds, 0, size, costs);
        for(int attempt = 1; attempt < ATTEMPTS; attempt++)
        {
            const std::vector<NBlock> blocks = SplitBlocks();
            this->tokens.clear();
            size_t pos = 0;
            for(const NBlock& block : blocks)
            {
                costs.Set(MakeCodesFor(block.counts));
                FindCheapest(matches, matchEnds, pos, pos + block.counts.size, costs);
                pos += block.counts.size;
            }
        }
    }

    // In 1/8 bits
    struct NCosts
    {
        static constexpr quint32 BIT = 8;

        void SetDefault()
        {
            this->literals.fill(8 * BIT);
            for(quint32 length = MIN_MATCH; length <= MAX_MATCH; length++)
            {
                this->lengths[length] = (6U + LENGTH_EXTRA[LENGTH_CODE_OF[length]]) * BIT;
            }
            for(quint32 code = 0; code < DISTANCE_SYMBOLS; code++)
            {
                this->distances[code] = (5U + (code < 4 ? 0 : code / 2 - 1)) * BIT;
            }
        }

        void Set(const NCodes& codes)
        {
            // Symbols that did not appear are possible, but expensive.
            constexpr quint32 UNUSED_BITS = 13;
            const auto getBits = [](quint8 length)
            {
                return length > 0 ? quint32{ length } : UNUSED_BITS;
            };
            for(size_t symbol = 0; symbol < this->literals.size(); symbol++)
            {
                this->literals[symbol] = getBits(codes.literalLengths[symbol]) * BIT;
            }
            for(quint32 length = MIN_MATCH; length <= MAX_MATCH; length++)
            {
                const size_t code = LENGTH_CODE_OF[length];
                this->lengths[length] = (getBits(codes.literalLengths[FIRST_LENGTH_SYMBOL + code]) + LENGTH_EXTRA[code]) * BIT;
            }
            for(quint32 code = 0; code < DISTANCE_SYMBOLS; code++)
            {
                this->distances[code] = (getBits(codes.distanceLengths[code]) + (code < 4 ? 0 : code / 2 - 1)) * BIT;
            }
        }

        std::array<quint32, 256> literals;
        std::array<quint32, MAX_MATCH + 1> lengths{};
        std::array<quint32, DISTANCE_SYMBOLS> distances;
    };

    // Adds the tokens for a part of the data. Positions are without the history.
    void FindCheapest(const std::vector<NMatch>& matches, const std::vector<quint32>& matchEnds, size_t begin, size_t end, const NCosts& costs)
    {
        struct NNode
        {
            quint32 cost;
            NToken token;
        };
        std::vector<NNode> nodes(end - begin + 1);
        nodes.back().cost = 0;
        for(size_t pos = end; pos-- > begin;)
        {
            NNode* const node = &nodes[pos - begin];
            const quint8 literal = this->data[this->historySize + pos];
            node->cost = node[1].cost + costs.literals[literal];
            node->token = { literal, 0 };

            quint32 length = MIN_MATCH;
            const quint32 limit = static_cast<quint32>(std::min<size_t>(end - pos, MAX_MATCH));
            for(size_t index = pos > 0 ? matchEnds[pos - 1] : 0; index < matchEnds[pos]; index++)
            {
                const NMatch& match = matches[index];
                const quint32 distanceCost = costs.distances[GetDistanceCode(match.distance).code];
                const quint32 maxLength = std::min(match.length, limit);
                for(; length <= maxLength; length++)
                {
                    const quint32 cost = distanceCost + costs.lengths[length] + node[length].cost;
                    if(cost < node->cost)
                    {
                        node->cost = cost;
                        node->token = { static_cast<quint16>(length), static_cast<quint16>(match.distance) };
                    }
                }
            }
        }
        for(size_t pos = 0; pos < end - begin;)
        {
            const NToken& token = nodes[pos].token;
            this->tokens.push_back(token);
            pos += token.distance == 0 ? 1 : token.length;
        }
    }

    struct NBlock
    {
        NCounts counts;
        size_t tokenEnd = 0;
    };

    // Starts a new block where the data changes so much that new codes pay off.
    [[nodiscard]] std::vector<NBlock> SplitBlocks() const
    {
        std::vector<NBlock> blocks;
        double lastEstimate = 0;
        size_t blockStart = 0;
        for(size_t start = 0; start < this->tokens.size(); start += PART_TOKENS)
        {
            const size_t end = std::min(start + PART_TOKENS, this->tokens.size());
            NBlock part;
            part.tokenEnd = end;
            for(size_t index = start; index < end; index++)
            {
                part.counts.Add(this->tokens[index]);
            }
            const double estimate = part.counts.Estimate();
            bool isJoined = false;
            if(!blocks.empty() && end - blockStart <= MAX_BLOCK_TOKENS)
            {
                NCounts sum = blocks.back().counts;
                sum.Add(part.counts);
                const double sumEstimate = sum.Estimate();
                if(sumEstimate <= lastEstimate + estimate)
                {
                    blocks.back() = { sum, end };
                    lastEstimate = sumEstimate;
                    isJoined = true;
                }
            }
            if(!isJoined)
            {
                blocks.push_back(part);
                lastEstimate = estimate;
                blockStart = start;
            }
        }
        return blocks;
    }

    void WriteBlocks(bool isLast)
    {
        const std::vector<NBlock> blocks = SplitBlocks();
        size_t tokenStart = 0;
        size_t pos = this->historySize;
        for(size_t index = 0; index < blocks.size(); index++)
        {
            const NBlock& block = blocks[index];
            const std::span<const NToken> blockTokens = std::span(this->tokens).subspan(tokenStart, block.tokenEnd - tokenStart);
            WriteBlock(block.counts, blockTokens, this->data.subspan(pos, block.counts.size), isLast && index + 1 == blocks.size());
            tokenStart = block.tokenEnd;
            pos += block.counts.size;
        }
    }

    void WriteBlock(const NCounts& counts, std::span<const NToken> blockTokens, std::span<const quint8> original, bool isLast)
    {
        static const NCodes fixedCodes = MakeFixedCodes();
        NCodes codes = MakeCodesFor(counts);
        const NCodeHeader header(codes);
        const quint64 dynamicSize = header.bitCount + codes.GetSize(counts) + codes.literalLengths[END_OF_BLOCK];
        const quint64 fixedSize = fixedCodes.GetSize(counts) + fixedCodes.literalLengths[END_OF_BLOCK];
        const quint64 partCount = (original.size() + MAX_STORED_SIZE - 1) / MAX_STORED_SIZE;
        const quint64 storedSize = original.size() * 8 + partCount * 40;

        const quint32 lastBit = isLast ? 1 : 0;
        if(storedSize <= std::min(dynamicSize, fixedSize))
        {
            WriteStored(original, isLast);
        }
        else if(fixedSize <= dynamicSize)
        {
            this->writer.Write(lastBit | (BLOCK_FIXED << 1), 3);
            WriteTokens(fixedCodes, blockTokens);
        }
        else
        {
            codes.MakeCodes();
            this->writer.Write(lastBit | (BLOCK_DYNAMIC << 1), 3);
            header.Write(this->writer);
            WriteTokens(codes, blockTokens);
        }
    }

    void WriteStored(std::span<const quint8> original, bool isLast)
    {
        while(!original.empty())
        {
            const size_t size = std::min(original.size(), MAX_STORED_SIZE);
            this->writer.Write((isLast && size == original.size() ? 1 : 0) | (BLOCK_STORED << 1), 3);
            this->writer.Align();
            this->writer.Write(static_cast<quint32>(size) | (~static_cast<quint32>(size) << 16), 32);
            this->writer.Align();
            this->writer.WriteBytes(original.first(size));
            original = original.subspan(size);
        }
    }

    void WriteTokens(const NCodes& codes, std::span<const NToken> blockTokens)
    {
        for(const NToken& token : blockTokens)
        {
            if(token.distance == 0)
            {
                this->writer.Write(codes.literalCodes[token.length], codes.literalLengths[token.length]);
                continue;
            }
            const quint32 lengthCode = LENGTH_CODE_OF[token.length];
            const quint32 symbol = FIRST_LENGTH_SYMBOL + lengthCode;
            const unsigned symbolBits = codes.literalLengths[symbol];
            this->writer.Write(codes.literalCodes[symbol] | (static_cast<quint32>(token.length - LENGTH_BASES[lengthCode]) << symbolBits), symbolBits + LENGTH_EXTRA[lengthCode]);
            const NDistanceCode distance = GetDistanceCode(token.distance);
            const unsigned distanceBits = codes.distanceLengths[distance.code];
            this->writer.Write(codes.distanceCodes[distance.code] | (distance.extra << distanceBits), distanceBits + distance.extraBits);
        }
        this->writer.Write(codes.literalCodes[END_OF_BLOCK], codes.literalLengths[END_OF_BLOCK]);
    }

    std::span<const quint8> data;
    size_t historySize;
    std::vector<NToken> tokens;
    NLsbBitWriter writer;
};

}

NDeflateEncoder::NDeflateEncoder(NPackLevel level)
    : level(level)
{
}

size_t NDeflateEncoder::GetBlockSize() const
{
    return BLOCK_SIZE;
}

size_t NDeflateEncoder::GetHistorySize() const
{
    return WINDOW_SIZE;
}

NOrderedPool::NStep NDeflateEncoder::Encode(std::span<const quint8> data, size_t historySize, bool isLast, NByteSink& sink)
{
    std::vector<quint8> packed = Pack(data, historySize, isLast, this->level);
    Advance(data.size() - historySize);
    return [packed = std::move(packed), &sink]
    {
        sink.Write(packed);
    };
}

std::vector<quint8> NDeflateEncoder::Pack(std::span<const quint8> data, size_t historySize, bool isLast, NPackLevel level)
{
    NDeflatePacker packer(data, historySize);
    std::vector<quint8> packed = packer.Pack(level, isLast);
    return packed;
}

NGzipEncoder::NGzipEncoder(NPackLevel level, QByteArray fileName, quint32 modified)
    : deflate(level)
    , fileName(std::move(fileName))
    , modified(modified)
{
}

size_t NGzipEncoder::GetBlockSize() const
{
    const size_t size = this->deflate.GetBlockSize();
    return size;
}

size_t NGzipEncoder::GetHistorySize() const
{
    const size_t size = this->deflate.GetHistorySize();
    return size;
}

void NGzipEncoder::Begin(NByteSink& sink)
{
    constexpr quint8 METHOD_DEFLATE = 8;
    constexpr quint8 FLAG_NAME = 8;
    constexpr quint8 SYSTEM_UNKNOWN = 255;
    std::array<quint8, 10> header{ 0x1F, 0x8B, METHOD_DEFLATE };
    header[3] = this->fileName.isEmpty() ? 0 : FLAG_NAME;
    qToLittleEndian(this->modified, header.data() + 4);
    header[9] = SYSTEM_UNKNOWN;
    sink.Write(header);
    if(!this->fileName.isEmpty())
    {
        sink.Write(reinterpret_cast<const quint8*>(this->fileName.constData()), static_cast<size_t>(this->fileName.size()) + 1); // with the final zero
    }
}

void NGzipEncoder::AddOriginal(std::span<const quint8> data)
{
    this->crc = NCrc32::Update(this->crc, data.data(), data.size());
    this->size += static_cast<quint32>(data.size());
}

void NGzipEncoder::Finish(NByteSink& sink)
{
    std::array<quint8, 8> trailer;
    qToLittleEndian(this->crc, trailer.data());
    qToLittleEndian(this->size, trailer.data() + 4);
    sink.Write(trailer);
}

NOrderedPool::NStep NGzipEncoder::Encode(std::span<const quint8> data, size_t historySize, bool isLast, NByteSink& sink)
{
    NOrderedPool::NStep step = this->deflate.Encode(data, historySize, isLast, sink);
    Advance(data.size() - historySize);
    return step;
}

}
