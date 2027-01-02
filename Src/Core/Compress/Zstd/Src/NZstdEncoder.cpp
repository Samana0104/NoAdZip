#include "NZstdEncoder.h"

#include "NFastBitWriter.h"
#include "NFseEncoder.h"
#include "NHuffmanLengths.h"
#include "NMatchFinder.h"
#include "NXxHash.h"
#include "NZstdDecoder.h"
#include "NZstdTables.h"

namespace NoAdZip
{

namespace
{

constexpr size_t MAX_BLOCK_SIZE = 128 * 1024;
constexpr quint32 MIN_MATCH = 4;
constexpr quint32 MIN_MATCH_BEST = 3;
constexpr quint32 REP_COUNT = 3;
constexpr unsigned MAX_HUFFMAN_BITS = 11;
constexpr size_t MIN_HUFFMAN_LITERALS = 32;
constexpr size_t STREAM_COUNT = 4;
constexpr size_t LITERAL_LENGTH_CODES = ZSTD_LITERAL_LENGTHS.size();
constexpr size_t MATCH_LENGTH_CODES = ZSTD_MATCH_LENGTHS.size();

// Codes for the short lengths. Longer ones follow from their highest bit.
constexpr size_t SMALL_LITERAL_LENGTHS = 64;
constexpr size_t SMALL_MATCH_LENGTHS = 128 + 3;

template <size_t SIZE, size_t CODES>
constexpr std::array<quint8, SIZE> MakeCodes(const std::array<NZstdLengthCode, CODES>& codes)
{
    std::array<quint8, SIZE> result{};
    size_t code = 0;
    for(size_t length = codes[0].base; length < SIZE; length++)
    {
        while(code + 1 < CODES && codes[code + 1].base <= length)
        {
            code++;
        }
        result[length] = static_cast<quint8>(code);
    }
    return result;
}

constexpr auto SMALL_LITERAL_CODES = MakeCodes<SMALL_LITERAL_LENGTHS>(ZSTD_LITERAL_LENGTHS);
constexpr auto SMALL_MATCH_CODES = MakeCodes<SMALL_MATCH_LENGTHS>(ZSTD_MATCH_LENGTHS);

quint8 GetLiteralLengthCode(quint32 length)
{
    quint32 code = 0;
    if(length < SMALL_LITERAL_LENGTHS)
    {
        code = SMALL_LITERAL_CODES[length];
    }
    else
    {
        code = static_cast<quint32>(std::bit_width(length)) - 1 + 19; // 64 has code 25
    }
    return static_cast<quint8>(code);
}

quint8 GetMatchLengthCode(quint32 length)
{
    quint32 code = 0;
    if(length < SMALL_MATCH_LENGTHS)
    {
        code = SMALL_MATCH_CODES[length];
    }
    else
    {
        code = static_cast<quint32>(std::bit_width(length - 3)) - 1 + 36; // 128 + 3 has code 43
    }
    return static_cast<quint8>(code);
}

struct NSequence
{
    quint32 literalLength;
    quint32 matchLength;
    quint32 offset; // 1 to 3 for one of the last offsets, otherwise the distance + 3
};

using NReps = std::array<quint32, REP_COUNT>;

// Turns a distance into the number that is stored, and remembers it as the last one.
quint32 UseDistance(NReps& reps, quint32 distance, bool hasLiterals)
{
    // Without literals, the last distance would just continue the match. So the numbers mean the next ones.
    size_t index = REP_COUNT;
    for(size_t rep = hasLiterals ? 0 : 1; rep < REP_COUNT && index == REP_COUNT; rep++)
    {
        index = reps[rep] == distance ? rep : REP_COUNT;
    }
    quint32 offset = distance + REP_COUNT;
    if(index < REP_COUNT)
    {
        offset = static_cast<quint32>(index) + (hasLiterals ? 1 : 0);
    }
    else if(!hasLiterals && reps[0] - 1 == distance)
    {
        offset = REP_COUNT;
    }
    const size_t last = std::min<size_t>(index, REP_COUNT - 1);
    for(size_t rep = last; rep > 0; rep--)
    {
        reps[rep] = reps[rep - 1];
    }
    reps[0] = distance;
    return offset;
}

struct NHuffmanCodes
{
    std::array<quint8, 256> lengths{};
    std::array<quint32, 256> codes{};
    unsigned maxBits = 0; // 0 if there is no table

    [[nodiscard]] quint64 GetSize(const std::array<quint32, 256>& counts) const
    {
        quint64 bits = 0;
        for(size_t symbol = 0; symbol < counts.size(); symbol++)
        {
            if(counts[symbol] > 0 && this->lengths[symbol] == 0)
            {
                return std::numeric_limits<quint64>::max();
            }
            bits += static_cast<quint64>(counts[symbol]) * this->lengths[symbol];
        }
        return bits;
    }
};

// Finds matches with two tables that only hold the newest position: one for 8 equal bytes, one for 5.
class NPairFinder final
{
public:
    static constexpr size_t LONG_BYTES = 8;

    explicit NPairFinder(const quint8* data)
        : data(data)
        , longPlaces(size_t{ 1 } << LONG_BITS)
        , shortPlaces(size_t{ 1 } << SHORT_BITS)
    {
    }

    [[gnu::always_inline]] inline quint32& GetLong(size_t pos)
    {
        return this->longPlaces[(Load64(pos) * FACTOR) >> (64 - LONG_BITS)];
    }

    [[gnu::always_inline]] inline quint32& GetShort(size_t pos)
    {
        constexpr unsigned UNUSED_BITS = 24; // of the 8 bytes
        return this->shortPlaces[((Load64(pos) << UNUSED_BITS) * FACTOR) >> (64 - SHORT_BITS)];
    }

    [[gnu::always_inline]] inline void Add(size_t pos)
    {
        GetLong(pos) = static_cast<quint32>(pos);
        GetShort(pos) = static_cast<quint32>(pos);
    }

    [[gnu::always_inline]] [[nodiscard]] inline quint64 Load64(size_t pos) const
    {
        return qFromLittleEndian<quint64>(this->data + pos);
    }

    [[gnu::always_inline]] [[nodiscard]] inline quint32 Load32(size_t pos) const
    {
        return qFromLittleEndian<quint32>(this->data + pos);
    }

private:
    static constexpr unsigned LONG_BITS = 17; // both tables fit into the second level of the cache
    static constexpr unsigned SHORT_BITS = 16;
    static constexpr quint64 FACTOR = 0x9E3779B97F4A7C15;

    const quint8* data;
    std::vector<quint32> longPlaces;
    std::vector<quint32> shortPlaces;
};

// The tables of the last compressed block, which the next one can use again
struct NTables
{
    NHuffmanCodes huffman;
    NFseEncoder literalLengths;
    NFseEncoder offsets;
    NFseEncoder matchLengths;
};

class NZstdPacker final
{
public:
    NZstdPacker(std::span<const quint8> data, NPackLevel level, const NPackMonitor* monitor)
        : data(data)
        , monitor(monitor)
    {
        if(level == NPackLevel::BEST)
        {
            const quint32 windowSize = static_cast<quint32>(std::max<size_t>(data.size(), 2)) - 1; // needs half of the memory for a power of two
            this->treeFinder.emplace(data, NTreeFinder::NSettings{ windowSize, TREE_DEPTH, LONG_MATCH, MIN_MATCH_BEST });
        }
        else if(level == NPackLevel::FAST)
        {
            this->pairFinder.emplace(data.data());
        }
        else
        {
            this->rowFinder.emplace(data, GetFinderSettings(data.size()));
        }
        this->out.reserve(data.size() / 2 + 32);
        this->literalBuffer.resize(std::min(data.size(), MAX_BLOCK_SIZE) + LITERAL_SLACK);
    }

    [[nodiscard]] std::vector<quint8> Pack()
    {
        WriteFrameHeader();
        size_t pos = 0;
        do
        {
            const size_t size = std::min(this->data.size() - pos, MAX_BLOCK_SIZE);
            PackBlock(pos, size);
            pos += size;
            if(this->monitor)
            {
                this->monitor->Advance(size);
            }
        } while(pos < this->data.size());

        NXxHash64 hash;
        hash.Update(this->data.data(), this->data.size());
        AddLe(this->out, hash.GetResult() & 0xFFFFFFFF, 4);
        return std::move(this->out);
    }

private:
    [[nodiscard]] static NRowFinder::NSettings GetFinderSettings(size_t size)
    {
        constexpr unsigned MAX_ROW_BITS = 16; // larger tables find a little more, but do not fit into the cache
        constexpr quint32 NICE_LENGTH = 96;
        constexpr unsigned HASH_BYTES = 5;
        return { static_cast<quint32>(std::max<size_t>(size, 1)), NRowFinder::ROW_SIZE, NICE_LENGTH, static_cast<quint32>(MAX_BLOCK_SIZE), MAX_ROW_BITS, HASH_BYTES };
    }

    static void AddLe(std::vector<quint8>& bytes, quint64 value, size_t size)
    {
        for(size_t index = 0; index < size; index++)
        {
            bytes.push_back(static_cast<quint8>(value >> (index * 8)));
        }
    }

    void WriteFrameHeader()
    {
        constexpr quint8 FLAG_CHECKSUM = 0x04;
        constexpr quint8 FLAG_SINGLE_SEGMENT = 0x20; // the window is as large as the data
        constexpr size_t TWO_BYTE_BASE = 256;
        AddLe(this->out, NZstdDecoder::MAGIC, 4);
        const size_t size = this->data.size();
        const size_t sizeCode = size < TWO_BYTE_BASE ? 0 : size < TWO_BYTE_BASE + 0x10000 ? 1
                                                                                          : 2;
        this->out.push_back(static_cast<quint8>((sizeCode << 6) | FLAG_SINGLE_SEGMENT | FLAG_CHECKSUM));
        AddLe(this->out, sizeCode == 1 ? size - TWO_BYTE_BASE : size, size_t{ 1 } << sizeCode);
    }

    void PackBlock(size_t start, size_t size)
    {
        const bool isLast = start + size == this->data.size();
        const std::span<const quint8> block = this->data.subspan(start, size);
        const auto writeHeader = [&](quint32 type, size_t headerSize)
        {
            AddLe(this->out, (isLast ? 1U : 0U) | (type << 1) | (headerSize << 3), 3);
        };

        if(size > MIN_MATCH && std::all_of(block.begin(), block.end(), [&block](quint8 byte)
                                           {
                                               return byte == block[0];
                                           }))
        {
            writeHeader(ZSTD_BLOCK_REPEAT, size);
            this->out.push_back(block[0]);
            if(this->treeFinder)
            {
                this->treeFinder->Skip(size); // it has to see all bytes in order
            }
            return;
        }

        const NReps oldReps = this->reps;
        StartSequences();
        if(this->treeFinder)
        {
            FindCheapest(start, start + size);
        }
        else if(this->pairFinder)
        {
            FindPairs(start, start + size);
        }
        else
        {
            FindSequences(start, start + size);
        }
        this->packed.clear();
        NTables newTables = this->tables;
        WriteLiterals(newTables);
        WriteSequences(newTables);
        if(this->packed.size() < size)
        {
            writeHeader(ZSTD_BLOCK_PACKED, this->packed.size());
            this->out.insert(this->out.end(), this->packed.begin(), this->packed.end());
            this->tables = newTables;
        }
        else
        {
            // The decoder does not see the sequences, so they do not count.
            this->reps = oldReps;
            writeHeader(ZSTD_BLOCK_RAW, size);
            this->out.insert(this->out.end(), block.begin(), block.end());
        }
    }

    void StartSequences()
    {
        this->literalEnd = this->literalBuffer.data();
        this->sequences.clear();
    }

    [[nodiscard]] std::span<const quint8> GetLiterals() const
    {
        return { this->literalBuffer.data(), static_cast<size_t>(this->literalEnd - this->literalBuffer.data()) };
    }

    // May read and write a little too far, so this is not for the end of the data.
    [[gnu::always_inline]] inline void AddShortLiterals(const quint8* from, size_t size)
    {
        constexpr size_t STEP = 16;
        static_assert(LITERAL_SLACK >= STEP);
        quint8* const target = this->literalEnd;
        this->literalEnd += size;
        for(size_t index = 0; index < size; index += STEP)
        {
            std::array<quint8, STEP> part;
            std::memcpy(part.data(), from + index, STEP);
            std::memcpy(target + index, part.data(), STEP);
        }
    }

    void AddLiterals(const quint8* from, size_t size)
    {
        std::copy_n(from, size, this->literalEnd);
        this->literalEnd += size;
    }

    // Takes the first match that it finds. Looks at the next position while the memory for this one is on its way.
    void FindPairs(size_t start, size_t end)
    {
        constexpr unsigned STEP_SHIFT = 8; // bigger steps after this many bytes without a match, as a power of two
        constexpr size_t TAIL = 16;        // that is not searched, so that everything can read and copy in large steps
        NPairFinder& finder = *this->pairFinder;
        const quint8* const bytes = this->data.data();
        size_t literalStart = start;
        const size_t limit = end - start > TAIL ? end - TAIL : start;
        size_t pos = std::max<size_t>(start, 1); // A table that is still empty points to 0.
        const auto store = [&](size_t length, quint32 distance)
        {
            const size_t literalLength = pos - literalStart;
            AddShortLiterals(bytes + literalStart, literalLength);
            this->sequences.push_back({ static_cast<quint32>(literalLength), static_cast<quint32>(length), UseDistance(this->reps, distance, literalLength > 0) });
            pos += length;
            literalStart = pos;
        };
        while(pos < limit)
        {
            size_t matchPos = 0;
            size_t length = 0;
            size_t next = pos + 1;
            size_t longPlace = finder.GetLong(pos);
            const size_t rep = this->reps[0];
            while(true)
            {
                finder.GetLong(pos) = static_cast<quint32>(pos);
                quint32& shortItem = finder.GetShort(pos);
                const size_t shortPlace = shortItem;
                shortItem = static_cast<quint32>(pos);
                if(rep <= pos && finder.Load32(pos + 1) == finder.Load32(pos + 1 - rep))
                {
                    pos++;
                    matchPos = pos - rep;
                    length = MIN_MATCH + NMatchFinder::CountEqual(bytes + matchPos + MIN_MATCH, bytes + pos + MIN_MATCH, end - pos - MIN_MATCH);
                    break;
                }
                if(finder.Load64(longPlace) == finder.Load64(pos))
                {
                    matchPos = longPlace;
                    length = NPairFinder::LONG_BYTES + NMatchFinder::CountEqual(bytes + matchPos + NPairFinder::LONG_BYTES, bytes + pos + NPairFinder::LONG_BYTES, end - pos - NPairFinder::LONG_BYTES);
                    break;
                }
                const size_t nextLongPlace = next < limit ? finder.GetLong(next) : 0;
                if(finder.Load32(shortPlace) == finder.Load32(pos))
                {
                    matchPos = shortPlace;
                    length = MIN_MATCH + NMatchFinder::CountEqual(bytes + matchPos + MIN_MATCH, bytes + pos + MIN_MATCH, end - pos - MIN_MATCH);
                    // A long match at the next position is often better.
                    if(next < limit && finder.Load64(nextLongPlace) == finder.Load64(next))
                    {
                        const size_t nextLength = NPairFinder::LONG_BYTES + NMatchFinder::CountEqual(bytes + nextLongPlace + NPairFinder::LONG_BYTES, bytes + next + NPairFinder::LONG_BYTES, end - next - NPairFinder::LONG_BYTES);
                        if(nextLength > length)
                        {
                            pos = next;
                            matchPos = nextLongPlace;
                            length = nextLength;
                        }
                    }
                    break;
                }
                if(next >= limit)
                {
                    break;
                }
                pos = next;
                longPlace = nextLongPlace;
                next += 1 + ((next - literalStart) >> STEP_SHIFT);
            }
            if(length == 0)
            {
                break;
            }
            const size_t foundPos = pos;
            while(pos > literalStart && matchPos > 0 && bytes[pos - 1] == bytes[matchPos - 1])
            {
                pos--;
                matchPos--;
                length++;
            }
            store(length, static_cast<quint32>(pos - matchPos));
            if(pos < limit)
            {
                finder.Add(foundPos + 2);
                finder.GetLong(pos - 2) = static_cast<quint32>(pos - 2);
                finder.GetShort(pos - 1) = static_cast<quint32>(pos - 1);
            }
            // The distance before the last one often goes on.
            while(pos < limit && this->reps[1] <= pos && finder.Load32(pos) == finder.Load32(pos - this->reps[1]))
            {
                const size_t distance = this->reps[1];
                finder.Add(pos);
                store(MIN_MATCH + NMatchFinder::CountEqual(bytes + pos - distance + MIN_MATCH, bytes + pos + MIN_MATCH, end - pos - MIN_MATCH), static_cast<quint32>(distance));
            }
        }
        AddLiterals(bytes + literalStart, end - literalStart);
    }

    struct NCandidate
    {
        NMatch match;
        int gain = 0; // about how many quarter bytes it saves
    };

    // Not inline, because there are not enough registers for more than this.
    [[gnu::noinline]] [[nodiscard]] NCandidate FindBest(size_t pos, size_t literalStart, size_t end, quint32 minLength)
    {
        constexpr int BYTE_GAIN = 4;
        NCandidate best;
        const size_t limit = end - pos;
        if(limit < MIN_MATCH)
        {
            return best;
        }
        const quint8* const current = this->data.data() + pos;
        const size_t firstRep = pos > literalStart ? 0 : 1;
        for(size_t rep = firstRep; rep < REP_COUNT; rep++)
        {
            const quint32 distance = this->reps[rep];
            if(distance > pos || std::memcmp(current - distance, current, MIN_MATCH) != 0)
            {
                continue;
            }
            const quint32 length = MIN_MATCH + static_cast<quint32>(NMatchFinder::CountEqual(current - distance + MIN_MATCH, current + MIN_MATCH, limit - MIN_MATCH));
            const int gain = static_cast<int>(length) * BYTE_GAIN - static_cast<int>(rep);
            if(gain > best.gain)
            {
                best = { { length, distance }, gain };
            }
        }
        NMatch match = this->rowFinder->Find(pos, std::max(minLength, best.match.length));
        match.length = static_cast<quint32>(std::min<size_t>(match.length, limit));
        const int gain = static_cast<int>(match.length) * BYTE_GAIN - static_cast<int>(std::bit_width(match.distance));
        if(match.length >= MIN_MATCH && gain > best.gain)
        {
            best = { match, gain };
        }
        return best;
    }

    // Finds matches in a block, and collects the literals between them.
    void FindSequences(size_t start, size_t end)
    {
        constexpr unsigned STEP_SHIFT = 7; // bigger steps after this many bytes without a match, as a power of two
        constexpr size_t MAX_WAIT = 1;
        const quint8* const bytes = this->data.data();
        size_t literalStart = start;
        size_t pos = start;
        while(pos + MIN_MATCH <= end)
        {
            NCandidate best = FindBest(pos, literalStart, end, 0);
            if(best.match.length == 0)
            {
                pos += 1 + ((pos - literalStart) >> STEP_SHIFT);
                continue;
            }
            // A later match has to be clearly better, because it adds literals.
            size_t bestPos = pos;
            for(size_t wait = 1; wait <= MAX_WAIT && bestPos + wait + MIN_MATCH <= end; wait++)
            {
                constexpr int WAIT_COST = 4;
                const NCandidate next = FindBest(bestPos + wait, literalStart, end, best.match.length - 1);
                if(next.gain > best.gain + static_cast<int>(wait) * WAIT_COST - 1)
                {
                    best = next;
                    bestPos += wait;
                    wait = 0;
                }
            }
            pos = bestPos;
            NMatch match = best.match;
            // The bytes before the match may be equal too.
            while(pos > literalStart && pos > match.distance && bytes[pos - 1] == bytes[pos - 1 - match.distance])
            {
                pos--;
                match.length++;
            }
            const quint32 literalLength = static_cast<quint32>(pos - literalStart);
            AddLiterals(bytes + literalStart, literalLength);
            this->sequences.push_back({ literalLength, match.length, UseDistance(this->reps, match.distance, literalLength > 0) });
            pos += match.length;
            literalStart = pos;
        }
        AddLiterals(bytes + literalStart, end - literalStart);
    }

    // How many 1/256 bits each choice takes, estimated from data that was packed already
    struct NPrices
    {
        static constexpr double BIT = 256;

        template <size_t SIZE>
        static void Set(std::array<quint32, SIZE>& prices, const std::array<quint32, SIZE>& counts)
        {
            double total = 0;
            for(const quint32 count : counts)
            {
                total += count + UNSEEN;
            }
            for(size_t symbol = 0; symbol < SIZE; symbol++)
            {
                prices[symbol] = static_cast<quint32>(std::log2(total / (counts[symbol] + UNSEEN)) * BIT);
            }
        }

        [[nodiscard]] quint32 GetLiteralRun(quint32 length) const
        {
            const quint8 code = GetLiteralLengthCode(length);
            return this->literalLengths[code] + ZSTD_LITERAL_LENGTHS[code].extraBits * static_cast<quint32>(BIT);
        }

        [[nodiscard]] quint32 GetMatchLength(quint32 length) const
        {
            const quint8 code = GetMatchLengthCode(length);
            return this->matchLengths[code] + ZSTD_MATCH_LENGTHS[code].extraBits * static_cast<quint32>(BIT);
        }

        [[nodiscard]] quint32 GetOffset(quint32 offset) const
        {
            const quint32 code = static_cast<quint32>(std::bit_width(offset)) - 1;
            return this->offsets[code] + code * static_cast<quint32>(BIT);
        }

        static constexpr double UNSEEN = 0.3; // counts for symbols that did not appear
        std::array<quint32, 256> literals{};
        std::array<quint32, LITERAL_LENGTH_CODES> literalLengths{};
        std::array<quint32, MATCH_LENGTH_CODES> matchLengths{};
        std::array<quint32, ZSTD_MAX_OFFSET_CODES> offsets{};
    };

    // The cheapest way to a position
    struct NNode
    {
        quint32 price;
        quint32 length; // of the last match, 0 after a literal
        quint32 distance;
        quint32 literalRun;
        NReps reps;
    };

    // Compares all ways through a block, with the prices that the previous attempt led to.
    void FindCheapest(size_t start, size_t end)
    {
        constexpr int ATTEMPTS = 2;
        FindAllMatches(start, end);
        const NReps startReps = this->reps;
        if(!this->hasPrices)
        {
            // Start with something plausible: the literals of this block, and lengths and distances that are all alike.
            std::array<quint32, 256> counts{};
            for(size_t pos = start; pos < end; pos++)
            {
                counts[this->data[pos]]++;
            }
            NPrices::Set(this->prices.literals, counts);
            this->prices.literalLengths.fill(3 * 256);
            this->prices.matchLengths.fill(4 * 256);
            this->prices.offsets.fill(4 * 256);
            this->hasPrices = true;
        }
        for(int attempt = 0; attempt < ATTEMPTS; attempt++)
        {
            this->reps = startReps;
            StartSequences();
            FindPath(start, end);
            UpdatePrices();
        }
    }

    void FindAllMatches(size_t start, size_t end)
    {
        this->matches.clear();
        this->matchEnds.resize(end - start);
        std::array<NMatch, LONG_MATCH + 1> found;
        const quint8* const bytes = this->data.data();
        for(size_t pos = start; pos < end; pos++)
        {
            const size_t limit = end - pos;
            const size_t count = this->treeFinder->Find(found.data());
            for(size_t index = 0; index < count; index++)
            {
                NMatch& match = found[index];
                if(match.length == LONG_MATCH)
                {
                    match.length = static_cast<quint32>(NMatchFinder::CountEqual(bytes + pos - match.distance, bytes + pos, limit));
                }
                match.length = static_cast<quint32>(std::min<size_t>(match.length, limit));
                if(match.length >= MIN_MATCH_BEST)
                {
                    this->matches.push_back(match);
                }
            }
            this->matchEnds[pos - start] = static_cast<quint32>(this->matches.size());
            if(count > 0 && found[count - 1].length >= LONG_MATCH)
            {
                // Nothing inside of a long match is of interest.
                const size_t skipCount = found[count - 1].length - 1;
                this->treeFinder->Skip(skipCount);
                std::fill_n(this->matchEnds.begin() + static_cast<ptrdiff_t>(pos - start) + 1, skipCount, static_cast<quint32>(this->matches.size()));
                pos += skipCount;
            }
        }
    }

    void FindPath(size_t start, size_t end)
    {
        const size_t size = end - start;
        const quint8* const bytes = this->data.data();
        this->nodes.resize(size + 1);
        for(NNode& node : this->nodes)
        {
            node.price = std::numeric_limits<quint32>::max();
        }
        this->nodes[0] = { this->prices.GetLiteralRun(0), 0, 0, 0, this->reps };
        const quint32 emptyRunPrice = this->prices.GetLiteralRun(0);

        const auto tryMatch = [&](size_t index, quint32 length, quint32 distance, quint32 price)
        {
            NNode& target = this->nodes[index + length];
            if(price < target.price)
            {
                target.price = price;
                target.length = length;
                target.distance = distance;
            }
        };

        size_t index = 0;
        while(index < size)
        {
            NNode& node = this->nodes[index];
            if(node.length > 0)
            {
                // The distances depend on the way to this node, which is final now.
                const NNode& previous = this->nodes[index - node.length];
                node.reps = previous.reps;
                UseDistance(node.reps, node.distance, previous.literalRun > 0);
                node.literalRun = 0;
            }
            const size_t pos = start + index;
            const size_t limit = size - index;

            NNode& next = this->nodes[index + 1];
            const quint32 literalPrice = node.price + this->prices.literals[bytes[pos]] + this->prices.GetLiteralRun(node.literalRun + 1) - this->prices.GetLiteralRun(node.literalRun);
            if(literalPrice < next.price)
            {
                next = { literalPrice, 0, 0, node.literalRun + 1, node.reps };
            }

            // The match lengths that were tried already, for a cheaper distance
            quint32 longest = 0;
            quint32 longestDistance = 0;
            const bool hasLiterals = node.literalRun > 0;
            for(quint32 offset = 1; offset <= REP_COUNT; offset++)
            {
                const size_t rep = offset - (hasLiterals ? 1 : 0);
                const quint32 distance = rep < REP_COUNT ? node.reps[rep] : node.reps[0] - 1;
                if(distance == 0 || distance > pos)
                {
                    continue;
                }
                const quint32 length = static_cast<quint32>(NMatchFinder::CountEqual(bytes + pos - distance, bytes + pos, limit));
                if(length < MIN_MATCH_BEST)
                {
                    continue;
                }
                if(length > longest)
                {
                    longest = length;
                    longestDistance = distance;
                }
                const quint32 basePrice = node.price + this->prices.GetOffset(offset) + emptyRunPrice;
                for(quint32 part = length >= LONG_MATCH ? length : MIN_MATCH_BEST; part <= length; part++)
                {
                    tryMatch(index, part, distance, basePrice + this->prices.GetMatchLength(part));
                }
            }

            quint32 part = MIN_MATCH_BEST;
            for(size_t item = index > 0 ? this->matchEnds[index - 1] : 0; item < this->matchEnds[index]; item++)
            {
                const NMatch& match = this->matches[item];
                const quint32 basePrice = node.price + this->prices.GetOffset(match.distance + REP_COUNT) + emptyRunPrice;
                if(match.length > longest)
                {
                    longest = match.length;
                    longestDistance = match.distance;
                }
                part = match.length >= LONG_MATCH ? match.length : part;
                for(; part <= match.length; part++)
                {
                    tryMatch(index, part, match.distance, basePrice + this->prices.GetMatchLength(part));
                }
            }
            if(longest >= LONG_MATCH)
            {
                NNode& target = this->nodes[index + longest];
                if(target.length != longest)
                {
                    target.length = longest;
                    target.distance = longestDistance;
                }
                index += longest;
            }
            else
            {
                index++;
            }
        }

        // Walk back from the end.
        for(size_t place = size; place > 0;)
        {
            const NNode& node = this->nodes[place];
            const quint32 length = std::max(node.length, 1U);
            this->path.push_back({ node.length, node.distance });
            place -= length;
        }
        size_t pos = start;
        quint32 literalLength = 0;
        for(; !this->path.empty(); this->path.pop_back())
        {
            const NMatch& match = this->path.back();
            if(match.length == 0)
            {
                *this->literalEnd++ = bytes[pos];
                literalLength++;
                pos++;
                continue;
            }
            this->sequences.push_back({ literalLength, match.length, UseDistance(this->reps, match.distance, literalLength > 0) });
            literalLength = 0;
            pos += match.length;
        }
    }

    void UpdatePrices()
    {
        std::array<quint32, 256> literalCounts{};
        std::array<quint32, LITERAL_LENGTH_CODES> literalLengthCounts{};
        std::array<quint32, MATCH_LENGTH_CODES> matchLengthCounts{};
        std::array<quint32, ZSTD_MAX_OFFSET_CODES> offsetCounts{};
        for(const quint8 literal : GetLiterals())
        {
            literalCounts[literal]++;
        }
        for(const NSequence& sequence : this->sequences)
        {
            literalLengthCounts[GetLiteralLengthCode(sequence.literalLength)]++;
            matchLengthCounts[GetMatchLengthCode(sequence.matchLength)]++;
            offsetCounts[static_cast<size_t>(std::bit_width(sequence.offset)) - 1]++;
        }
        NPrices::Set(this->prices.literals, literalCounts);
        NPrices::Set(this->prices.literalLengths, literalLengthCounts);
        NPrices::Set(this->prices.matchLengths, matchLengthCounts);
        NPrices::Set(this->prices.offsets, offsetCounts);
    }

    // The header of literals that are not compressed
    void WriteLiteralHeader(quint32 type, size_t size)
    {
        if(size < 32)
        {
            this->packed.push_back(static_cast<quint8>(type | (size << 3)));
        }
        else if(size < 4096)
        {
            AddLe(this->packed, type | (1U << 2) | (size << 4), 2);
        }
        else
        {
            AddLe(this->packed, type | (3U << 2) | (size << 4), 3);
        }
    }

    // Four tables, because the same byte twice in a row would have to wait for its own count.
    [[nodiscard]] static std::array<quint32, 256> CountBytes(std::span<const quint8> bytes)
    {
        constexpr size_t TABLE_COUNT = 4;
        std::array<std::array<quint32, 256>, TABLE_COUNT> tables{};
        size_t pos = 0;
        for(; pos + TABLE_COUNT <= bytes.size(); pos += TABLE_COUNT)
        {
            for(size_t table = 0; table < TABLE_COUNT; table++)
            {
                tables[table][bytes[pos + table]]++;
            }
        }
        for(; pos < bytes.size(); pos++)
        {
            tables[0][bytes[pos]]++;
        }
        for(size_t value = 0; value < tables[0].size(); value++)
        {
            tables[0][value] += tables[1][value] + tables[2][value] + tables[3][value];
        }
        return tables[0];
    }

    void WriteLiterals(NTables& newTables)
    {
        const std::span<const quint8> literals = GetLiterals();
        const size_t count = literals.size();
        const std::array<quint32, 256> counts = CountBytes(literals);
        if(count > 1 && counts[literals[0]] == count)
        {
            WriteLiteralHeader(ZSTD_LITERALS_REPEAT, count);
            this->packed.push_back(literals[0]);
            return;
        }

        if(count >= MIN_HUFFMAN_LITERALS)
        {
            NHuffmanCodes codes;
            NHuffmanLengths::Make(counts, MAX_HUFFMAN_BITS, codes.lengths);
            codes.maxBits = *std::max_element(codes.lengths.begin(), codes.lengths.end());
            const std::vector<quint8> description = DescribeHuffman(codes);
            const quint64 newSize = description.empty() ? count : codes.GetSize(counts) / 8 + description.size();
            const quint64 oldBits = newTables.huffman.maxBits > 0 ? newTables.huffman.GetSize(counts) : std::numeric_limits<quint64>::max();
            const quint64 oldSize = oldBits / 8;
            const size_t minGain = (count >> 6) + 2;
            if(std::min(newSize, oldSize) + minGain < count)
            {
                const bool isOld = oldSize <= newSize;
                if(!isOld)
                {
                    MakeHuffmanCodes(codes);
                    newTables.huffman = codes;
                }
                const size_t start = this->packed.size();
                WriteHuffmanLiterals(newTables.huffman, isOld ? std::vector<quint8>() : description);
                if(this->packed.size() - start < count)
                {
                    return;
                }
                // The end marks of the streams cost more than expected.
                this->packed.resize(start);
                newTables.huffman = this->tables.huffman;
            }
        }
        WriteLiteralHeader(ZSTD_LITERALS_RAW, count);
        this->packed.insert(this->packed.end(), literals.begin(), literals.end());
    }

    // The longest codes come first, unlike in most other formats.
    static void MakeHuffmanCodes(NHuffmanCodes& codes)
    {
        quint32 position = 0;
        for(unsigned length = codes.maxBits; length > 0; length--)
        {
            for(size_t symbol = 0; symbol < codes.lengths.size(); symbol++)
            {
                if(codes.lengths[symbol] == length)
                {
                    codes.codes[symbol] = position >> (codes.maxBits - length);
                    position += 1U << (codes.maxBits - length);
                }
            }
        }
    }

    // Empty if the format cannot describe the table
    [[nodiscard]] static std::vector<quint8> DescribeHuffman(const NHuffmanCodes& codes)
    {
        constexpr size_t MAX_DIRECT = 128;
        std::array<quint8, 256> weights{};
        size_t symbolCount = 0;
        for(size_t symbol = 0; symbol < weights.size(); symbol++)
        {
            if(codes.lengths[symbol] > 0)
            {
                weights[symbol] = static_cast<quint8>(codes.maxBits + 1 - codes.lengths[symbol]);
                symbolCount = symbol + 1;
            }
        }
        const size_t count = symbolCount - 1; // the last weight follows from the others
        std::vector<quint8> result = PackWeights(std::span(weights).first(count));
        if(count <= MAX_DIRECT && (result.empty() || result.size() > 1 + (count + 1) / 2))
        {
            result.clear();
            result.push_back(static_cast<quint8>(127 + count));
            for(size_t index = 0; index < count; index += 2)
            {
                result.push_back(static_cast<quint8>((weights[index] << 4) | (index + 1 < count ? weights[index + 1] : 0)));
            }
        }
        return result;
    }

    // Empty if it is not possible
    [[nodiscard]] static std::vector<quint8> PackWeights(std::span<const quint8> weights)
    {
        constexpr size_t MAX_SIZE = 127;
        std::array<quint32, MAX_HUFFMAN_BITS + 1> counts{};
        for(const quint8 weight : weights)
        {
            counts[weight]++;
        }
        const quint32 total = static_cast<quint32>(weights.size());
        if(total < 3 || *std::max_element(counts.begin(), counts.end()) == total)
        {
            return {};
        }
        std::vector<quint8> result{ 0 };
        const unsigned bits = NFseEncoder::ChooseBits(counts, total, ZSTD_MAX_WEIGHT_TABLE_BITS);
        const NFseEncoder::NShares shares = NFseEncoder::MakeShares(counts, total, bits);
        NFseEncoder::WriteShares(shares, bits, result);
        NFseEncoder encoder;
        encoder.Build(shares, counts.size(), bits);

        // Two states take turns.
        NLsbBitWriter writer;
        std::array<quint32, 2> states{};
        states[(total - 1) % 2] = encoder.Start(weights[total - 1]);
        states[(total - 2) % 2] = encoder.Start(weights[total - 2]);
        for(size_t index = total - 2; index-- > 0;)
        {
            encoder.Encode(writer, states[index % 2], weights[index]);
        }
        encoder.Finish(writer, states[1]);
        encoder.Finish(writer, states[0]);
        FinishStream(writer, result);
        if(result.size() - 1 > MAX_SIZE)
        {
            result.clear();
        }
        else
        {
            result[0] = static_cast<quint8>(result.size() - 1);
        }
        return result;
    }

    // The decoder reads the stream backwards and looks for the last 1 bit.
    static void FinishStream(NLsbBitWriter& writer, std::vector<quint8>& bytes)
    {
        writer.Write(1, 1);
        writer.Align();
        bytes.insert(bytes.end(), writer.GetBytes().begin(), writer.GetBytes().end());
    }

    void WriteHuffmanLiterals(const NHuffmanCodes& codes, const std::vector<quint8>& description)
    {
        const std::span<const quint8> literals = GetLiterals();
        const size_t count = literals.size();
        const bool isSingle = count < 256;
        // The code in the low half, its length in the high half
        std::array<quint32, 256> items;
        for(size_t symbol = 0; symbol < items.size(); symbol++)
        {
            items[symbol] = codes.codes[symbol] | (static_cast<quint32>(codes.lengths[symbol]) << 16);
        }
        this->streamBuffer.resize(std::max(this->streamBuffer.size(), count * MAX_HUFFMAN_BITS / 8 + STREAM_COUNT * (NFastBitWriter::SLACK + 1)));
        quint8* streamEnd = this->streamBuffer.data();
        const auto writeStream = [&](std::span<const quint8> part)
        {
            constexpr size_t STEP = 5; // this many codes fit between two flushes
            static_assert(STEP * MAX_HUFFMAN_BITS <= 56);
            NFastBitWriter writer(streamEnd);
            const quint8* pos = part.data() + part.size();
            const auto writeNext = [&]
            {
                const quint32 item = items[*--pos];
                writer.Write(item & 0xFFFF, item >> 16);
            };
            for(size_t rest = part.size() % STEP; rest > 0; rest--)
            {
                writeNext();
            }
            writer.Flush();
            while(pos > part.data())
            {
                for(size_t index = 0; index < STEP; index++)
                {
                    writeNext();
                }
                writer.Flush();
            }
            writer.Write(1, 1); // The decoder reads backwards and looks for this bit.
            const quint8* const start = streamEnd;
            streamEnd = writer.Finish();
            return static_cast<size_t>(streamEnd - start);
        };
        std::vector<quint8> jumps;
        if(isSingle)
        {
            writeStream(literals);
        }
        else
        {
            const size_t partSize = (count + STREAM_COUNT - 1) / STREAM_COUNT;
            for(size_t stream = 0; stream < STREAM_COUNT; stream++)
            {
                const size_t start = stream * partSize;
                const size_t size = writeStream(literals.subspan(start, std::min(partSize, count - start)));
                if(stream + 1 < STREAM_COUNT)
                {
                    AddLe(jumps, size, 2);
                }
            }
        }

        const std::span<const quint8> streams(this->streamBuffer.data(), streamEnd);
        const size_t packedSize = description.size() + jumps.size() + streams.size();
        const quint64 type = description.empty() ? ZSTD_LITERALS_SAME_TABLE : ZSTD_LITERALS_NEW_TABLE;
        const size_t maxSize = std::max(count, packedSize);
        if(maxSize < 1024)
        {
            AddLe(this->packed, type | ((isSingle ? 0ULL : 1ULL) << 2) | (count << 4) | (static_cast<quint64>(packedSize) << 14), 3);
        }
        else if(maxSize < 16384)
        {
            AddLe(this->packed, type | (2ULL << 2) | (count << 4) | (static_cast<quint64>(packedSize) << 18), 4);
        }
        else
        {
            AddLe(this->packed, type | (3ULL << 2) | (count << 4) | (static_cast<quint64>(packedSize) << 22), 5);
        }
        this->packed.insert(this->packed.end(), description.begin(), description.end());
        this->packed.insert(this->packed.end(), jumps.begin(), jumps.end());
        this->packed.insert(this->packed.end(), streams.begin(), streams.end());
    }

    [[nodiscard]] static NFseEncoder MakeDefaultTable(std::span<const qint16> defaultShares, unsigned bits)
    {
        NFseEncoder::NShares shares{};
        std::copy(defaultShares.begin(), defaultShares.end(), shares.begin());
        NFseEncoder table;
        table.Build(shares, defaultShares.size(), bits);
        return table;
    }

    // Chooses the cheapest table for one kind of codes and writes its description. Returns the mode.
    [[nodiscard]] quint32 ChooseTable(NFseEncoder& table, std::span<const quint32> counts, const NFseEncoder& defaultTable, unsigned maxBits)
    {
        const quint32 total = static_cast<quint32>(this->sequences.size());
        const auto single = std::find(counts.begin(), counts.end(), total);
        if(single != counts.end() && total > 2)
        {
            const quint8 symbol = static_cast<quint8>(single - counts.begin());
            table.BuildSingle(symbol);
            this->packed.push_back(symbol);
            return ZSTD_TABLE_SINGLE;
        }

        const double defaultCost = defaultTable.GetCost(counts);
        const double oldCost = table.IsValid() ? table.GetCost(counts) : std::numeric_limits<double>::infinity();

        double newCost = std::numeric_limits<double>::infinity();
        std::vector<quint8> description;
        NFseEncoder newTable;
        if(single == counts.end())
        {
            const unsigned bits = NFseEncoder::ChooseBits(counts, total, maxBits);
            const NFseEncoder::NShares newShares = NFseEncoder::MakeShares(counts, total, bits);
            NFseEncoder::WriteShares(newShares, bits, description);
            newTable.Build(newShares, counts.size(), bits);
            newCost = newTable.GetCost(counts) + static_cast<double>(description.size()) * 8;
        }

        quint32 mode = ZSTD_TABLE_FSE;
        if(oldCost <= std::min(defaultCost, newCost) && oldCost < std::numeric_limits<double>::infinity())
        {
            mode = ZSTD_TABLE_REPEAT;
        }
        else if(defaultCost <= newCost)
        {
            table = defaultTable;
            mode = ZSTD_TABLE_PREDEFINED;
        }
        else
        {
            table = newTable;
            this->packed.insert(this->packed.end(), description.begin(), description.end());
        }
        return mode;
    }

    void WriteSequences(NTables& newTables)
    {
        const size_t count = this->sequences.size();
        if(count < 128)
        {
            this->packed.push_back(static_cast<quint8>(count));
        }
        else if(count < ZSTD_LONG_SEQUENCE_COUNT)
        {
            this->packed.push_back(static_cast<quint8>((count >> 8) + 128));
            this->packed.push_back(static_cast<quint8>(count));
        }
        else
        {
            this->packed.push_back(0xFF);
            AddLe(this->packed, count - ZSTD_LONG_SEQUENCE_COUNT, 2);
        }
        if(count == 0)
        {
            return;
        }

        std::vector<NCodes>& codes = this->sequenceCodes;
        codes.resize(count);
        std::array<quint32, LITERAL_LENGTH_CODES> literalCounts{};
        std::array<quint32, ZSTD_MAX_OFFSET_CODES> offsetCounts{};
        std::array<quint32, MATCH_LENGTH_CODES> matchCounts{};
        for(size_t index = 0; index < count; index++)
        {
            const NSequence& sequence = this->sequences[index];
            codes[index] = { GetLiteralLengthCode(sequence.literalLength), static_cast<quint8>(std::bit_width(sequence.offset) - 1), GetMatchLengthCode(sequence.matchLength) };
            literalCounts[codes[index].literalLength]++;
            offsetCounts[codes[index].offset]++;
            matchCounts[codes[index].matchLength]++;
        }

        static const NFseEncoder DEFAULT_LITERAL_LENGTHS = MakeDefaultTable(ZSTD_DEFAULT_LITERAL_COUNTS, 6);
        static const NFseEncoder DEFAULT_OFFSETS = MakeDefaultTable(ZSTD_DEFAULT_OFFSET_COUNTS, 5);
        static const NFseEncoder DEFAULT_MATCH_LENGTHS = MakeDefaultTable(ZSTD_DEFAULT_MATCH_COUNTS, 6);
        const size_t modePos = this->packed.size();
        this->packed.push_back(0);
        const quint32 literalMode = ChooseTable(newTables.literalLengths, literalCounts, DEFAULT_LITERAL_LENGTHS, 9);
        const quint32 offsetMode = ChooseTable(newTables.offsets, offsetCounts, DEFAULT_OFFSETS, 8);
        const quint32 matchMode = ChooseTable(newTables.matchLengths, matchCounts, DEFAULT_MATCH_LENGTHS, 9);
        this->packed[modePos] = static_cast<quint8>((literalMode << 6) | (offsetMode << 4) | (matchMode << 2));

        // Everything goes from the last sequence to the first, and in the opposite order of the decoder.
        constexpr size_t MAX_SEQUENCE_SIZE = 12; // three codes and their extra bits
        const size_t start = this->packed.size();
        this->packed.resize(start + (count + 1) * MAX_SEQUENCE_SIZE + NFastBitWriter::SLACK);
        NFastBitWriter writer(this->packed.data() + start);
        const auto writeExtra = [&](size_t index)
        {
            const NSequence& sequence = this->sequences[index];
            const NZstdLengthCode& literalCode = ZSTD_LITERAL_LENGTHS[codes[index].literalLength];
            const NZstdLengthCode& matchCode = ZSTD_MATCH_LENGTHS[codes[index].matchLength];
            writer.Write(sequence.literalLength - literalCode.base, literalCode.extraBits);
            writer.Flush();
            writer.Write(sequence.matchLength - matchCode.base, matchCode.extraBits);
            writer.Write(sequence.offset - (1U << codes[index].offset), codes[index].offset);
            writer.Flush();
        };
        const NCodes& last = codes[count - 1];
        quint32 literalState = newTables.literalLengths.Start(last.literalLength);
        quint32 offsetState = newTables.offsets.Start(last.offset);
        quint32 matchState = newTables.matchLengths.Start(last.matchLength);
        writeExtra(count - 1);
        for(size_t index = count - 1; index-- > 0;)
        {
            newTables.offsets.Encode(writer, offsetState, codes[index].offset);
            newTables.matchLengths.Encode(writer, matchState, codes[index].matchLength);
            newTables.literalLengths.Encode(writer, literalState, codes[index].literalLength);
            writeExtra(index);
        }
        newTables.matchLengths.Finish(writer, matchState);
        newTables.offsets.Finish(writer, offsetState);
        newTables.literalLengths.Finish(writer, literalState);
        writer.Write(1, 1); // The decoder reads backwards and looks for this bit.
        this->packed.resize(static_cast<size_t>(writer.Finish() - this->packed.data()));
    }

    std::span<const quint8> data;
    const NPackMonitor* monitor;           // may be nullptr
    std::optional<NPairFinder> pairFinder; // for the fast level
    std::optional<NRowFinder> rowFinder;   // for the normal level
    std::optional<NTreeFinder> treeFinder; // only for the best level
    std::vector<quint8> out;
    std::vector<quint8> packed; // the current block
    static constexpr size_t LITERAL_SLACK = 16;
    std::vector<quint8> literalBuffer;
    quint8* literalEnd = nullptr;
    std::vector<quint8> streamBuffer;
    std::vector<NSequence> sequences;
    struct NCodes
    {
        quint8 literalLength;
        quint8 offset;
        quint8 matchLength;
    };
    std::vector<NCodes> sequenceCodes;
    NReps reps{ 1, 4, 8 };
    NTables tables;

    // For the best level
    static constexpr quint32 TREE_DEPTH = 96;
    static constexpr quint32 LONG_MATCH = 256; // used without comparing prices
    std::vector<NMatch> matches;
    std::vector<quint32> matchEnds; // where the matches of a position end in the list
    std::vector<NNode> nodes;
    std::vector<NMatch> path;
    NPrices prices;
    bool hasPrices = false;
};

}

NZstdEncoder::NZstdEncoder(NPackLevel level)
    : level(level)
{
}

size_t NZstdEncoder::GetBlockSize() const
{
    constexpr size_t MEGA = 1024 * 1024;
    const size_t size = this->level == NPackLevel::FAST ? 2 * MEGA : this->level == NPackLevel::NORMAL ? 8 * MEGA
                                                                                                       : 16 * MEGA;
    return size;
}

quint64 NZstdEncoder::GetBlockMemory() const
{
    constexpr quint64 HASH_MEMORY = 32ULL * 1024 * 1024;
    const quint64 itemSize = this->level == NPackLevel::BEST ? 8 : 0;
    return GetBlockSize() * (itemSize + 2) + HASH_MEMORY;
}

NOrderedPool::NStep NZstdEncoder::Encode(std::span<const quint8> data, [[maybe_unused]] size_t historySize, [[maybe_unused]] bool isLast, NByteSink& sink)
{
    return [packed = NZstdPacker(data, this->level, this->monitor).Pack(), &sink]
    {
        sink.Write(packed);
    };
}

}
