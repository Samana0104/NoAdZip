#pragma once

#include "NMatchFinder.h"

namespace NoAdZip
{

// Finds matches within 32 KB, for Deflate. Like NChainFinder, but its tables hold only the low 16 bits of the positions, so that they
// stay in the cache even when two threads share it. A position that is too old looks like another one, but the data is always compared.
class NNearFinder final
{
public:
    static constexpr quint32 WINDOW_SIZE = 32 * 1024;
    static constexpr quint32 MIN_MATCH = 3;
    static constexpr size_t MIN_LEFT = 5; // Find needs this many bytes from the next position on

    // maxLength: of a match. niceLength: long enough to stop looking.
    NNearFinder(std::span<const quint8> data, quint32 maxLength, quint32 niceLength)
        : data(data.data())
        , size(data.size())
        , maxLength(maxLength)
        , niceLength(niceLength)
        , heads(size_t{ 1 } << HASH_BITS)
        , threeHeads(size_t{ 1 } << THREE_BITS)
        , chain(WINDOW_SIZE)
    {
        if(CanFind())
        {
            HashNext();
        }
    }

    [[nodiscard]] bool CanFind() const
    {
        return this->pos + MIN_LEFT <= this->size;
    }

    // Finds the longest match with more than minLength bytes at the next position, and moves on by 1. Returns length 0 if there is none.
    // depth: how many places to compare
    [[gnu::always_inline]] [[nodiscard]] inline NMatch Find(quint32 minLength, quint32 depth)
    {
        const quint8* const current = this->data + this->pos;
        const quint32 value = Load(current);
        const quint32 place = static_cast<quint32>(this->pos);
        const quint32 limit = static_cast<quint32>(std::min<size_t>(this->maxLength, this->size - this->pos));
        const quint32 maxDistance = static_cast<quint32>(std::min<size_t>(this->pos, WINDOW_SIZE));
        quint32 distance = GetDistance(place, this->heads[this->nextHash]);
        const quint32 threeDistance = GetDistance(place, this->threeHeads[this->nextThreeHash]);
        AddNext();

        NMatch best;
        quint32 bestLength = minLength;
        if(bestLength < MIN_MATCH && threeDistance - 1 < maxDistance && ((Load(current - threeDistance) ^ value) & THREE_BYTES) == 0)
        {
            bestLength = MIN_MATCH;
            best = { MIN_MATCH, threeDistance };
        }
        bestLength = std::max<quint32>(bestLength, MIN_MATCH);
        // A distance of 0 becomes the largest number here.
        while(distance - 1 < maxDistance && bestLength < limit)
        {
            const quint8* const other = current - distance;
            // To be longer, the match also has to continue after the best length.
            const size_t check = bestLength + 1 - sizeof(quint32);
            if(Load(other + check) == Load(current + check) && Load(other) == value)
            {
                const quint32 length = static_cast<quint32>(NMatchFinder::CountEqual(other, current, limit));
                if(length > bestLength)
                {
                    bestLength = length;
                    best = { length, distance };
                    if(length >= this->niceLength)
                    {
                        break;
                    }
                }
            }
            depth--;
            const quint32 next = GetDistance(place, this->chain[(place - distance) % WINDOW_SIZE]);
            if(depth == 0 || next <= distance)
            {
                break; // the item was used again by a later position
            }
            distance = next;
        }
        return best;
    }

    // Moves on without looking for matches.
    [[gnu::always_inline]] inline void Skip(size_t count)
    {
        for(; count > 0 && CanFind(); count--)
        {
            AddNext();
        }
        this->pos += count;
    }

    // Moves on, and later matches can not start at the bytes in between.
    inline void Jump(size_t count)
    {
        this->pos += count;
        if(CanFind())
        {
            HashNext();
        }
    }

private:
    static constexpr unsigned HASH_BITS = 16;
    static constexpr unsigned THREE_BITS = 15;
    static constexpr quint32 THREE_BYTES = 0xFFFFFF;
    static constexpr quint32 HASH_FACTOR = 0x9E3779B1;

    [[gnu::always_inline]] [[nodiscard]] static inline quint32 Load(const quint8* bytes)
    {
        return qFromLittleEndian<quint32>(bytes);
    }

    [[gnu::always_inline]] [[nodiscard]] static inline quint32 GetDistance(quint32 place, quint16 other)
    {
        return static_cast<quint16>(place - other);
    }

    [[gnu::always_inline]] inline void HashNext()
    {
        const quint32 value = Load(this->data + this->pos);
        this->nextHash = (value * HASH_FACTOR) >> (32 - HASH_BITS);
        this->nextThreeHash = ((value << 8) * HASH_FACTOR) >> (32 - THREE_BITS);
    }

    [[gnu::always_inline]] inline void AddNext()
    {
        quint16& head = this->heads[this->nextHash];
        this->chain[this->pos % WINDOW_SIZE] = head;
        head = static_cast<quint16>(this->pos);
        this->threeHeads[this->nextThreeHash] = static_cast<quint16>(this->pos);
        this->pos++;
        if(this->pos + sizeof(quint32) <= this->size) [[likely]]
        {
            HashNext();
            __builtin_prefetch(&this->heads[this->nextHash], 1);
            __builtin_prefetch(&this->threeHeads[this->nextThreeHash], 1);
        }
    }

    const quint8* data;
    size_t size;
    quint32 maxLength;
    quint32 niceLength;
    size_t pos = 0;
    quint32 nextHash = 0;
    quint32 nextThreeHash = 0;
    std::vector<quint16> heads;
    std::vector<quint16> threeHeads;
    std::vector<quint16> chain;
};

}
