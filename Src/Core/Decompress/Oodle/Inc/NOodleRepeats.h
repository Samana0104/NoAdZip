#pragma once

#include "NOodleArray.h"

namespace NoAdZip
{

// Where repeated bytes are and how many there are. The common part of each number is in an array, and the other bits are in two
// streams at the end of the chunk: one from the front, and one from the back.
class NOodleRepeats final
{
public:
    // Reads the arrays. The bits come later.
    void ReadDistances(NOodleInput& input, size_t maxCount);
    void ReadLengths(NOodleInput& input, size_t maxCount);
    // Reads the bits and makes the numbers. Everything that is left belongs to them.
    void ReadBits(std::span<const quint8> data);

    [[nodiscard]] std::span<const quint32> GetDistances() const
    {
        return this->distances;
    }

    [[nodiscard]] std::span<const quint32> GetLengths() const
    {
        return this->lengths;
    }

private:
    using NFront = NOodleBits<false>;
    using NBack = NOodleBits<true>;

    void MakeDistances(NFront& front, NBack& back);

    NOodleArray::NBytes distanceCodes;
    NOodleArray::NBytes distanceLows; // added after the scale
    quint32 scale = 0;                // 0: an older way to store distances
    NOodleArray::NBytes lengthCodes;
    std::vector<quint32> distances;
    std::vector<quint32> lengths;
};

// The distances that were used last. The one that is used moves to the front.
template <size_t count>
class NOodleRecent final
{
public:
    NOodleRecent()
    {
        constexpr quint32 FIRST_DISTANCE = 8;
        this->items.fill(FIRST_DISTANCE);
    }

    [[nodiscard]] quint32 GetLast() const
    {
        return this->items.front();
    }

    // index: count takes the next new one from distances
    void Use(size_t index, std::span<const quint32>& distances)
    {
        quint32 distance = 0;
        if(index < count)
        {
            distance = this->items[index];
        }
        else
        {
            if(distances.empty())
            {
                ThrowDamaged();
            }
            distance = distances.front();
            distances = distances.subspan(1);
            index = count - 1;
        }
        for(; index > 0; index--)
        {
            this->items[index] = this->items[index - 1];
        }
        this->items.front() = distance;
    }

private:
    std::array<quint32, count> items{};
};

}
