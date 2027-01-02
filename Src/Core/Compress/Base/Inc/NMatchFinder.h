#pragma once

#include <QtEndian>

#if defined(__SSE2__)
#include <emmintrin.h>
#endif

namespace NoAdZip
{

// A part of the data that appeared before
struct NMatch
{
    quint32 length = 0;
    quint32 distance = 0; // at least 1
};

// Finds matches for encoders. All data has to be in memory, and shorter than 4 GB.
class NMatchFinder
{
public:
    // Returns how many bytes are equal, at most limit.
    [[gnu::always_inline]] [[nodiscard]] static inline size_t CountEqual(const quint8* first, const quint8* second, size_t limit)
    {
        size_t count = 0;
        while(count + sizeof(quint64) <= limit)
        {
            const quint64 difference = qFromLittleEndian<quint64>(first + count) ^ qFromLittleEndian<quint64>(second + count);
            if(difference != 0)
            {
                return count + static_cast<size_t>(std::countr_zero(difference)) / 8;
            }
            count += sizeof(quint64);
        }
        while(count < limit && first[count] == second[count])
        {
            count++;
        }
        return count;
    }

protected:
    NMatchFinder(std::span<const quint8> data, quint32 windowSize);
    ~NMatchFinder() = default;

    [[gnu::always_inline]] [[nodiscard]] static inline quint32 Hash(quint32 value, unsigned bits)
    {
        return (value * HASH_FACTOR) >> (32 - bits);
    }

    // The number of hash bits that suits the size of the data
    [[nodiscard]] unsigned GetHashBits(unsigned maxBits) const;

    static constexpr quint32 EMPTY = 0; // tables hold positions plus 1
    static constexpr size_t HASH_BYTES = 4;

    std::span<const quint8> data;
    quint32 windowSize; // the largest distance
    quint32 windowMask; // for tables with one item for each position in the window
    quint32 pos = 0;    // the next position to add

private:
    static constexpr quint32 HASH_FACTOR = 0x9E3779B1;
};

// Links positions with the same hash in a chain. Fast, and finds only the longest match.
class NChainFinder final : public NMatchFinder
{
public:
    struct NSettings
    {
        quint32 windowSize = 0;
        quint32 depth = 0;      // positions to try
        quint32 niceLength = 0; // long enough to stop looking
        quint32 maxLength = 0;
        bool canUseThreeBytes = false; // otherwise matches have at least 4 bytes
    };

    NChainFinder(std::span<const quint8> data, const NSettings& settings);

    // Finds the longest match with more than minLength bytes at a position. Positions have to rise.
    // Returns length 0 if there is none.
    [[nodiscard]] NMatch Find(size_t position, quint32 minLength);

private:
    void AddUntil(size_t position);

    static constexpr unsigned THREE_BITS = 15;
    static constexpr quint32 THREE_MAX_DISTANCE = 8192; // short matches from far away cost more than literals

    NSettings settings;
    unsigned hashBits;
    std::vector<quint32> heads;
    std::vector<quint32> chain;
    std::vector<quint32> threeHeads;
};

// Keeps the last positions with the same hash in one cache line, with a byte of the hash that sorts out most of the wrong ones.
// Much faster than chains for large windows, where every step to another position has to wait for the memory.
class NRowFinder final : public NMatchFinder
{
public:
    struct NSettings
    {
        quint32 windowSize = 0;
        quint32 depth = 0;      // positions to compare, at most ROW_SIZE
        quint32 niceLength = 0; // long enough to stop looking
        quint32 maxLength = 0;
        unsigned maxRowBits = 0; // the size of the table, as a power of two
        unsigned hashBytes = 4;  // the shortest match, 4 or 5. Fewer places to compare with 5
    };

    NRowFinder(std::span<const quint8> data, const NSettings& settings);

    // Finds the longest match with more than minLength bytes at a position. Positions have to rise.
    // Returns length 0 if there is none.
    [[gnu::always_inline]] [[nodiscard]] inline NMatch Find(size_t position, quint32 minLength);

    static constexpr quint32 ROW_SIZE = 12;

private:
    struct alignas(64) NRow
    {
        std::array<quint32, ROW_SIZE> places;
        std::array<quint8, ROW_SIZE> tags;
        quint32 newest; // the others follow, from new to old
    };

    // The lowest bits are the tag, and the others choose the row. This is not a struct, because compilers put those together in
    // memory, which takes longer than the rest of the work.
    static constexpr unsigned TAG_BITS = 8;
    [[gnu::always_inline]] [[nodiscard]] inline quint32 GetHash(const quint8* bytes) const;
    // One bit for each place with the tag
    [[gnu::always_inline]] [[nodiscard]] static inline quint32 FindTag(const NRow& row, quint8 tag);
    [[gnu::always_inline]] inline void AddUntil(size_t position);
    void FillHashes();

    NSettings settings;
    unsigned rowBits;
    size_t hashEnd; // positions from here on have too few bytes to add them
    unsigned hashShift;
    static constexpr size_t MAX_GAP = 64;
    static constexpr size_t PREFETCH_DISTANCE = 8;
    std::array<quint32, PREFETCH_DISTANCE> nextHashes{}; // of the positions from pos on
    std::vector<NRow> rows;
};

inline quint32 NRowFinder::GetHash(const quint8* bytes) const
{
    constexpr quint64 FACTOR = 0xCF1BBCDCB7A56463;
    const quint64 value = qFromLittleEndian<quint64>(bytes) << this->hashShift;
    const quint32 hash = static_cast<quint32>((value * FACTOR) >> (64 - TAG_BITS - this->rowBits));
    return hash;
}

inline quint32 NRowFinder::FindTag(const NRow& row, quint8 tag)
{
    constexpr quint32 ALL_PLACES = (1U << ROW_SIZE) - 1;
#if defined(__SSE2__)
    static_assert(offsetof(NRow, tags) + sizeof(__m128i) <= sizeof(NRow));
    const __m128i tags = _mm_loadu_si128(reinterpret_cast<const __m128i*>(row.tags.data()));
    const quint32 found = static_cast<quint32>(_mm_movemask_epi8(_mm_cmpeq_epi8(tags, _mm_set1_epi8(static_cast<char>(tag)))));
#else
    quint32 found = 0;
    for(quint32 place = 0; place < ROW_SIZE; place++)
    {
        found |= (row.tags[place] == tag ? 1U : 0U) << place;
    }
#endif
    return found & ALL_PLACES;
}

inline void NRowFinder::AddUntil(size_t position)
{
    const size_t end = std::min(position, this->hashEnd);
    // The inside of long matches is hardly ever useful, because the start of the match finds the same data.
    if(end > this->pos + MAX_GAP)
    {
        this->pos = static_cast<quint32>(end - MAX_GAP);
        FillHashes();
    }
    const quint8* const bytes = this->data.data();
    NRow* const table = this->rows.data();
    size_t next = this->pos;
    for(; next < end; next++)
    {
        quint32& item = this->nextHashes[next % PREFETCH_DISTANCE];
        const quint32 hash = item;
        if(next + PREFETCH_DISTANCE < this->hashEnd) [[likely]]
        {
            const quint32 later = GetHash(bytes + next + PREFETCH_DISTANCE);
            __builtin_prefetch(&table[later >> TAG_BITS], 1);
            item = later;
        }
        NRow& row = table[hash >> TAG_BITS];
        const quint32 newest = row.newest > 0 ? row.newest - 1 : ROW_SIZE - 1;
        row.newest = newest;
        row.places[newest] = static_cast<quint32>(next + 1);
        row.tags[newest] = static_cast<quint8>(hash);
    }
    this->pos = static_cast<quint32>(next);
}

inline NMatch NRowFinder::Find(size_t position, quint32 minLength)
{
    AddUntil(position);
    NMatch best;
    const quint32 limit = static_cast<quint32>(std::min<size_t>(this->settings.maxLength, this->data.size() - position));
    if(position >= this->hashEnd || minLength >= limit)
    {
        return best;
    }
    const quint8* const current = this->data.data() + position;
    const quint32 lowest = position > this->windowSize ? static_cast<quint32>(position) - this->windowSize : 0;
    quint32 bestLength = std::max<quint32>(minLength, this->settings.hashBytes - 1);

    const quint32 hash = position == this->pos ? this->nextHashes[position % PREFETCH_DISTANCE] : GetHash(current);
    const NRow& row = this->rows[hash >> TAG_BITS];
    const quint32 found = FindTag(row, static_cast<quint8>(hash));
    // Turn it around, so that the newest position is the lowest bit. The bits above ROW_SIZE are there twice.
    quint32 left = ((found | (found << ROW_SIZE)) >> row.newest) & ((1U << ROW_SIZE) - 1);
    for(quint32 count = 0; left != 0 && count < this->settings.depth; count++)
    {
        const quint32 place = row.newest + static_cast<quint32>(std::countr_zero(left));
        left &= left - 1;
        const quint32 candidate = row.places[place < ROW_SIZE ? place : place - ROW_SIZE];
        if(candidate <= lowest)
        {
            break; // and all others are older
        }
        const quint32 start = candidate - 1;
        const quint8* const other = this->data.data() + start;
        // To be longer, the match also has to continue after the best length.
        const size_t check = bestLength + 1 - sizeof(quint32);
        if(qFromLittleEndian<quint32>(other + check) != qFromLittleEndian<quint32>(current + check))
        {
            continue;
        }
        const quint32 length = static_cast<quint32>(CountEqual(other, current, limit));
        if(length > bestLength)
        {
            bestLength = length;
            best = { length, static_cast<quint32>(position) - start };
            if(length >= this->settings.niceLength || length == limit)
            {
                break;
            }
        }
    }
    return best;
}

// Keeps the positions with the same hash in a binary tree, sorted by the data that follows.
// Finds the nearest match for every length.
class NTreeFinder final : public NMatchFinder
{
public:
    struct NSettings
    {
        quint32 windowSize = 0;
        quint32 depth = 0;
        quint32 maxLength = 0;
        quint32 minLength = 0; // 2 or 3
    };

    NTreeFinder(std::span<const quint8> data, const NSettings& settings);

    // Finds the matches at the next position and moves on by 1. Length and distance rise from match to match.
    // matches needs room for maxLength items. Returns the number of matches.
    [[nodiscard]] size_t Find(NMatch* matches);
    // Adds positions without looking for matches.
    void Skip(size_t count);

private:
    template <bool IS_FINDING>
    size_t Advance(NMatch* matches);

    static constexpr unsigned TWO_BITS = 16; // one item for each pair of bytes
    static constexpr unsigned THREE_BITS = 16;

    NSettings settings;
    unsigned hashBits;
    std::vector<quint32> heads;
    std::vector<quint32> children; // two for each position in the window: smaller, larger
    std::vector<quint32> twoHeads;
    std::vector<quint32> threeHeads;
};

}
