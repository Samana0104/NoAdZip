#pragma once

#include <QtEndian>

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
    };

    NRowFinder(std::span<const quint8> data, const NSettings& settings);

    // Finds the longest match with more than minLength bytes at a position. Positions have to rise.
    // Returns length 0 if there is none.
    [[nodiscard]] NMatch Find(size_t position, quint32 minLength);

    static constexpr quint32 ROW_SIZE = 12;

private:
    struct alignas(64) NRow
    {
        std::array<quint32, ROW_SIZE> places;
        std::array<quint8, ROW_SIZE> tags;
        quint32 newest; // the others follow, from new to old
    };

    struct NHash
    {
        size_t row;
        quint8 tag;
    };

    [[nodiscard]] NHash GetHash(size_t position) const;
    // One bit for each place with the tag
    [[nodiscard]] static quint32 FindTag(const NRow& row, quint8 tag);
    void AddUntil(size_t position);

    NSettings settings;
    unsigned rowBits;
    size_t hashEnd; // positions from here on have too few bytes to add them
    std::vector<NRow> rows;
};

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
