#include "NDeflateEncoder.h"

#include <QtEndian>

#include "NCrc32.h"
#include "NFastBitWriter.h"
#include "NHuffmanLengths.h"
#include "NNearFinder.h"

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

// A literal or a match in 32 bits, from the lowest one: the kind, the symbol of the distance, and the extra bits of the distance.
// Counting and writing do the same for both, because the processor can not guess which one comes next.
class NToken final
{
public:
    static constexpr quint32 KINDS = 512; // 256 literals, then the lengths from MIN_MATCH on
    static constexpr quint32 LENGTH_KIND = 256;
    static constexpr quint32 DISTANCES = 32;
    static constexpr quint32 NO_DISTANCE = 30; // the symbol for a literal

    NToken() = default;

    explicit NToken(quint8 literal)
        : bits(literal | (NO_DISTANCE << SYMBOL_POS))
    {
    }

    NToken(quint32 length, const NDistanceCode& distance)
        : bits((LENGTH_KIND + length - MIN_MATCH) | (distance.code << SYMBOL_POS) | (distance.extra << EXTRA_POS))
    {
    }

    [[nodiscard]] quint32 GetKind() const
    {
        return this->bits % KINDS;
    }

    [[nodiscard]] quint32 GetSymbol() const
    {
        return (this->bits >> SYMBOL_POS) % DISTANCES;
    }

    [[nodiscard]] quint32 GetExtra() const
    {
        return this->bits >> EXTRA_POS;
    }

    // How many bytes it stands for
    [[nodiscard]] quint32 GetSize() const
    {
        const quint32 kind = GetKind();
        return kind < LENGTH_KIND ? 1 : kind - LENGTH_KIND + MIN_MATCH;
    }

private:
    static constexpr unsigned SYMBOL_POS = 9;
    static constexpr unsigned EXTRA_POS = 14;

    quint32 bits;
};

// Nearly exact, but much faster than std::log2. value must not be 0.
[[gnu::always_inline]] inline float GetLog2(quint32 value)
{
    constexpr unsigned MANTISSA_BITS = 23;
    constexpr quint32 EXPONENT_OF_ONE = 127U << MANTISSA_BITS;
    const quint32 bits = std::bit_cast<quint32>(static_cast<float>(value));
    const float exponent = static_cast<float>(static_cast<qint32>(bits >> MANTISSA_BITS) - 127);
    const float part = std::bit_cast<float>((bits & ((1U << MANTISSA_BITS) - 1)) | EXPONENT_OF_ONE); // from 1 to 2
    // A curve through log2 with an error below 0.0002
    const float log = ((((-0.0800109F * part + 0.6355111F) * part - 2.0994023F) * part + 4.0496169F) * part) - 2.5056147F;
    return exponent + log;
}

struct NCounts
{
    std::array<quint32, LITERAL_SYMBOLS> literals{};
    std::array<quint32, DISTANCE_SYMBOLS> distances{};
    size_t size = 0; // original bytes

    void Add(std::span<const NToken> tokens)
    {
        std::array<quint32, NToken::KINDS> kinds{};
        std::array<quint32, NToken::DISTANCES> symbols{};
        for(const NToken& token : tokens)
        {
            kinds[token.GetKind()]++;
            symbols[token.GetSymbol()]++;
        }
        for(quint32 literal = 0; literal < NToken::LENGTH_KIND; literal++)
        {
            this->literals[literal] += kinds[literal];
            this->size += kinds[literal];
        }
        for(quint32 length = MIN_MATCH; length <= MAX_MATCH; length++)
        {
            const quint32 count = kinds[NToken::LENGTH_KIND + length - MIN_MATCH];
            this->literals[FIRST_LENGTH_SYMBOL + LENGTH_CODE_OF[length]] += count;
            this->size += size_t{ count } * length;
        }
        for(size_t symbol = 0; symbol < DISTANCE_SYMBOLS; symbol++)
        {
            this->distances[symbol] += symbols[symbol];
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
        constexpr float SYMBOL_BITS = 3.5F; // for the code length of a symbol in the header
        const auto addTable = [](const auto& counts)
        {
            quint32 total = 0;
            float bits = 0;
            for(const quint32 count : counts)
            {
                if(count > 0)
                {
                    total += count;
                    bits += SYMBOL_BITS - static_cast<float>(count) * GetLog2(count);
                }
            }
            if(total > 0)
            {
                bits += static_cast<float>(total) * GetLog2(total);
            }
            return static_cast<double>(bits);
        };
        const double estimate = addTable(this->literals) + addTable(this->distances);
        return estimate;
    }
};

// Says if a short match takes fewer bits than its literals. In text it often does not. Learns from the tokens that were found so far.
class NShortMatchPrices final
{
public:
    static constexpr quint32 MAX_LENGTH = 4; // longer matches are always worth it

    // Starts with the bytes that are common in the data.
    explicit NShortMatchPrices(std::span<const quint8> data)
    {
        constexpr size_t SAMPLE_COUNT = 16 * 1024;
        constexpr float FIRST_LENGTH_BITS = 6;
        constexpr float FIRST_DISTANCE_BITS = 4;
        std::array<quint32, LITERALS> counts{};
        const size_t step = data.size() / SAMPLE_COUNT + 1;
        for(size_t pos = 0; pos < data.size(); pos += step)
        {
            counts[data[pos]]++;
        }
        SetBits(this->literals, counts, static_cast<quint32>(data.size() / step));
        this->lengths.fill(FIRST_LENGTH_BITS);
        this->distances.fill(FIRST_DISTANCE_BITS);
        AddExtraBits();
    }

    void Learn(std::span<const NToken> tokens)
    {
        NCounts counts;
        counts.Add(tokens);
        const quint32 total = static_cast<quint32>(tokens.size());
        const quint32 literalCount = std::accumulate(counts.literals.begin(), counts.literals.begin() + LITERALS, 0U);
        SetBits(this->literals, counts.literals, total);
        SetBits(this->lengths, std::span(counts.literals).subspan(FIRST_LENGTH_SYMBOL), total);
        SetBits(this->distances, counts.distances, total - literalCount);
        AddExtraBits();
    }

    // original: the bytes of the match. Its length must be at most MAX_LENGTH.
    [[gnu::always_inline]] [[nodiscard]] inline bool IsWorth(const NMatch& match, const quint8* original) const
    {
        float literalBits = 0;
        for(quint32 index = 0; index < match.length; index++)
        {
            literalBits += this->literals[original[index]];
        }
        return this->lengths[match.length - MIN_MATCH] + this->distances[GetDistanceCode(match.distance).code] <= literalBits;
    }

private:
    static constexpr size_t LITERALS = 256;
    static constexpr size_t LENGTHS = MAX_LENGTH - MIN_MATCH + 1;

    // A symbol that did not appear counts as half a symbol.
    template <size_t SIZE>
    static void SetBits(std::array<float, SIZE>& bits, std::span<const quint32> counts, quint32 total)
    {
        const float totalBits = GetLog2(2 * total + static_cast<quint32>(SIZE));
        for(size_t symbol = 0; symbol < SIZE; symbol++)
        {
            bits[symbol] = totalBits - GetLog2(2 * counts[symbol] + 1);
        }
    }

    void AddExtraBits()
    {
        for(size_t symbol = 4; symbol < DISTANCE_SYMBOLS; symbol++)
        {
            this->distances[symbol] += static_cast<float>(symbol / 2 - 1);
        }
    }

    std::array<float, LITERALS> literals;
    std::array<float, LENGTHS> lengths;
    std::array<float, DISTANCE_SYMBOLS> distances;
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
        , tokens(GetTokenBuffer(data.size() - historySize)) // never more than one for each byte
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

    // Each thread keeps its buffer, because new memory from the system is slow. Only one packer at a time can use it.
    [[nodiscard]] static NToken* GetTokenBuffer(size_t count)
    {
        static thread_local std::unique_ptr<NToken[]> buffer;
        static thread_local size_t size = 0;
        if(size < count)
        {
            buffer = std::make_unique_for_overwrite<NToken[]>(count);
            size = count;
        }
        return buffer.get();
    }

    // The first match is taken, unless there is a better one a byte later.
    void ParseLazy(NPackLevel level)
    {
        constexpr quint32 NICE_LENGTH = 32;
        constexpr ptrdiff_t FIRST_TOKENS = 256; // after these, the prices are set for the first time
        constexpr ptrdiff_t PRICE_TOKENS = 4096;
        constexpr unsigned MISS_BITS = 6; // After each 64 bytes without a match, one more byte is left out between two searches.
        constexpr size_t MAX_JUMP = 15;
        const bool isFast = level == NPackLevel::FAST;
        const quint32 depth = isFast ? 1 : 8;
        const size_t size = this->data.size();
        size_t pos = this->historySize;
        NToken* out = this->tokens;
        const auto addLiteral = [&]
        {
            *out++ = NToken(this->data[pos++]);
        };
        NNearFinder finder(this->data, MAX_MATCH, NICE_LENGTH);
        finder.Skip(pos);
        size_t missCount = 0;
        NShortMatchPrices prices(this->data.subspan(pos));
        const NToken* lastPriced = out;
        const NToken* nextPriced = out + FIRST_TOKENS;
        while(finder.CanFind())
        {
            if(out >= nextPriced) [[unlikely]]
            {
                prices.Learn({ lastPriced, out });
                lastPriced = out;
                nextPriced = out + std::min<ptrdiff_t>(out - this->tokens, PRICE_TOKENS);
            }
            NMatch match = finder.Find(MIN_MATCH - 1, depth);
            if(match.length == 0 || (match.length <= NShortMatchPrices::MAX_LENGTH && !prices.IsWorth(match, this->data.data() + pos)))
            {
                addLiteral();
                missCount++;
                const size_t jump = std::min({ missCount >> MISS_BITS, MAX_JUMP, size - pos });
                if(jump > 0) [[unlikely]]
                {
                    // Data that is already compressed
                    for(size_t count = 0; count < jump; count++)
                    {
                        addLiteral();
                    }
                    finder.Jump(jump);
                }
                continue;
            }
            missCount = 0;
            size_t passed = 1;
            while(!isFast && match.length < NICE_LENGTH && finder.CanFind())
            {
                const NMatch next = finder.Find(match.length - 1, depth / 2);
                passed = 2;
                if(next.length == 0 || !IsBetter(next, match))
                {
                    break;
                }
                addLiteral();
                match = next;
                passed = 1;
            }
            *out++ = NToken(match.length, GetDistanceCode(match.distance));
            pos += match.length;
            finder.Skip(match.length - passed);
        }
        while(pos < size)
        {
            addLiteral();
        }
        this->tokenCount = static_cast<size_t>(out - this->tokens);
    }

    // Accepts a match one byte later only if it saves enough. Far matches cost more bits.
    [[nodiscard]] static bool IsBetter(const NMatch& next, const NMatch& match)
    {
        const int gain = 4 * (static_cast<int>(next.length) - static_cast<int>(match.length)) + static_cast<int>(std::bit_width(match.distance)) - static_cast<int>(std::bit_width(next.distance));
        return gain > 2;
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
            this->tokenCount = 0;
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
            node->token = NToken(literal);

            quint32 length = MIN_MATCH;
            const quint32 limit = static_cast<quint32>(std::min<size_t>(end - pos, MAX_MATCH));
            for(size_t index = pos > 0 ? matchEnds[pos - 1] : 0; index < matchEnds[pos]; index++)
            {
                const NMatch& match = matches[index];
                const NDistanceCode distance = GetDistanceCode(match.distance);
                const quint32 distanceCost = costs.distances[distance.code];
                const quint32 maxLength = std::min(match.length, limit);
                for(; length <= maxLength; length++)
                {
                    const quint32 cost = distanceCost + costs.lengths[length] + node[length].cost;
                    if(cost < node->cost)
                    {
                        node->cost = cost;
                        node->token = NToken(length, distance);
                    }
                }
            }
        }
        for(size_t pos = 0; pos < end - begin;)
        {
            const NToken& token = nodes[pos].token;
            this->tokens[this->tokenCount++] = token;
            pos += token.GetSize();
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
        for(size_t start = 0; start < this->tokenCount; start += PART_TOKENS)
        {
            const size_t end = std::min(start + PART_TOKENS, this->tokenCount);
            NBlock part;
            part.tokenEnd = end;
            part.counts.Add(std::span<const NToken>(this->tokens + start, end - start));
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
            const std::span<const NToken> blockTokens = std::span<const NToken>(this->tokens + tokenStart, block.tokenEnd - tokenStart);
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
            WriteTokens(fixedCodes, blockTokens, fixedSize);
        }
        else
        {
            codes.MakeCodes();
            this->writer.Write(lastBit | (BLOCK_DYNAMIC << 1), 3);
            header.Write(this->writer);
            WriteTokens(codes, blockTokens, dynamicSize);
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

    // bitCount: what the tokens take with these codes
    void WriteTokens(const NCodes& codes, std::span<const NToken> blockTokens, quint64 bitCount)
    {
        // What to write for each kind. The highest byte holds the number of bits.
        constexpr unsigned COUNT_POS = 24;
        constexpr quint32 BITS_MASK = (1U << COUNT_POS) - 1;
        std::array<quint32, NToken::KINDS> kinds;
        for(quint32 literal = 0; literal < NToken::LENGTH_KIND; literal++)
        {
            kinds[literal] = codes.literalCodes[literal] | (static_cast<quint32>(codes.literalLengths[literal]) << COUNT_POS);
        }
        for(quint32 length = MIN_MATCH; length <= MAX_MATCH; length++)
        {
            const size_t code = LENGTH_CODE_OF[length];
            const quint32 codeBits = codes.literalLengths[FIRST_LENGTH_SYMBOL + code];
            const quint32 extra = length - LENGTH_BASES[code];
            kinds[NToken::LENGTH_KIND + length - MIN_MATCH] = codes.literalCodes[FIRST_LENGTH_SYMBOL + code] | (extra << codeBits) | ((codeBits + LENGTH_EXTRA[code]) << COUNT_POS);
        }
        // For distances, there is also the number of bits without the extra ones. Nothing is written for a literal.
        constexpr unsigned CODE_COUNT_POS = 16;
        constexpr quint32 CODE_MASK = (1U << CODE_COUNT_POS) - 1;
        std::array<quint32, NToken::DISTANCES> distances{};
        for(quint32 symbol = 0; symbol < DISTANCE_SYMBOLS; symbol++)
        {
            const quint32 codeBits = codes.distanceLengths[symbol];
            const quint32 extraBits = symbol < 4 ? 0 : symbol / 2 - 1;
            distances[symbol] = codes.distanceCodes[symbol] | (codeBits << CODE_COUNT_POS) | ((codeBits + extraBits) << COUNT_POS);
        }
        this->writer.WriteFast(static_cast<size_t>(bitCount / 8 + 1), [&](NFastBitWriter& out)
                               {
                                   for(const NToken& token : blockTokens)
                                   {
                                       const quint32 kind = kinds[token.GetKind()];
                                       const quint32 distance = distances[token.GetSymbol()];
                                       out.Write(kind & BITS_MASK, kind >> COUNT_POS);
                                       out.Write((distance & CODE_MASK) | (quint64{ token.GetExtra() } << ((distance >> CODE_COUNT_POS) & 0xFF)), distance >> COUNT_POS);
                                       out.Flush();
                                   }
                                   out.Write(codes.literalCodes[END_OF_BLOCK], codes.literalLengths[END_OF_BLOCK]);
                                   out.Flush();
                               });
    }

    std::span<const quint8> data;
    size_t historySize;
    NToken* tokens;
    size_t tokenCount = 0;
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
