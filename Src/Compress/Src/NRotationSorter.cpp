#include "NRotationSorter.h"

#include <QtEndian>

namespace NoAdZip
{

namespace
{

constexpr size_t KEY_SIZE = sizeof(quint64);
constexpr size_t BUCKET_COUNT = 65536;
constexpr size_t MAX_WORK_FACTOR = 30; // for each byte. Repetitive data needs more.
constexpr size_t SMALL_GROUP = 24;

}

const std::vector<quint32>& NRotationSorter::Sort(std::span<const quint8> data)
{
    this->size = data.size();
    this->bytes.resize(this->size + KEY_SIZE);
    std::copy(data.begin(), data.end(), this->bytes.begin());
    for(size_t index = 0; index < KEY_SIZE; index++)
    {
        this->bytes[this->size + index] = data[index % this->size];
    }
    this->starts.resize(this->size);
    SortBuckets();

    this->leftWork = this->size * MAX_WORK_FACTOR;
    bool isSorted = true;
    size_t begin = 0;
    for(size_t bucket = 0; bucket < BUCKET_COUNT && isSorted; bucket++)
    {
        const size_t end = this->bucketEnds[bucket];
        if(end - begin > 1)
        {
            isSorted = SortGroup(std::span(this->starts).subspan(begin, end - begin), 2);
        }
        begin = end;
    }
    if(!isSorted)
    {
        SortBuckets();
        SortByDoubling();
    }
    return this->starts;
}

void NRotationSorter::SortBuckets()
{
    this->bucketEnds.assign(BUCKET_COUNT + 1, 0);
    const auto getBucket = [this](size_t start)
    {
        return (static_cast<size_t>(this->bytes[start]) << 8) | this->bytes[start + 1];
    };
    for(size_t start = 0; start < this->size; start++)
    {
        this->bucketEnds[getBucket(start) + 1]++;
    }
    // Shifted by one, so that each item is the start of its bucket now and the end after filling.
    std::partial_sum(this->bucketEnds.begin(), this->bucketEnds.end(), this->bucketEnds.begin());
    for(size_t start = 0; start < this->size; start++)
    {
        this->starts[this->bucketEnds[getBucket(start)]++] = static_cast<quint32>(start);
    }
}

quint64 NRotationSorter::GetKey(quint32 start, size_t depth) const
{
    size_t pos = start + depth;
    if(pos >= this->size)
    {
        pos -= this->size;
    }
    return qFromBigEndian<quint64>(this->bytes.data() + pos);
}

void NRotationSorter::SortFew(std::span<NItem> items)
{
    for(size_t index = 1; index < items.size(); index++)
    {
        const NItem item = items[index];
        size_t slot = index;
        for(; slot > 0 && items[slot - 1].key > item.key; slot--)
        {
            items[slot] = items[slot - 1];
        }
        items[slot] = item;
    }
}

bool NRotationSorter::SortGroup(std::span<quint32> group, size_t depth)
{
    while(true)
    {
        if(depth >= this->size)
        {
            return true; // equal rotations, in any order
        }
        if(this->leftWork < group.size())
        {
            return false;
        }
        this->leftWork -= group.size();

        // The items are used again by the groups inside this one, so the starts go back first.
        this->items.resize(std::max(this->items.size(), group.size()));
        const std::span<NItem> sorted = std::span(this->items).first(group.size());
        for(size_t index = 0; index < group.size(); index++)
        {
            sorted[index] = { GetKey(group[index], depth), group[index] };
        }
        if(group.size() <= SMALL_GROUP)
        {
            SortFew(sorted);
        }
        else
        {
            std::sort(sorted.begin(), sorted.end(), [](const NItem& first, const NItem& second)
                      {
                          return first.key < second.key;
                      });
        }
        const bool isAllEqual = sorted.front().key == sorted.back().key;
        if(isAllEqual)
        {
            depth += KEY_SIZE; // the order did not change
            continue;
        }

        // Mark the ends of the groups with equal keys in the highest bit.
        constexpr quint32 END_BIT = 1U << 31;
        bool hasGroups = false;
        for(size_t index = 0; index < group.size(); index++)
        {
            const bool isEnd = index + 1 == group.size() || sorted[index].key != sorted[index + 1].key;
            group[index] = sorted[index].start | (isEnd ? END_BIT : 0);
            hasGroups = hasGroups || !isEnd;
        }
        if(!hasGroups)
        {
            for(quint32& start : group)
            {
                start &= ~END_BIT;
            }
            return true;
        }
        size_t begin = 0;
        for(size_t index = 0; index < group.size(); index++)
        {
            if((group[index] & END_BIT) == 0)
            {
                continue;
            }
            group[index] &= ~END_BIT;
            if(index > begin && !SortGroup(group.subspan(begin, index + 1 - begin), depth + KEY_SIZE))
            {
                return false;
            }
            begin = index + 1;
        }
        return true;
    }
}

void NRotationSorter::SortByDoubling()
{
    std::vector<quint32> ranks(this->size); // the first place of the group of each rotation
    std::vector<quint32> next(this->size);
    std::vector<quint32> places(this->size);
    size_t begin = 0;
    for(size_t bucket = 0; bucket < BUCKET_COUNT; bucket++)
    {
        const size_t end = this->bucketEnds[bucket];
        for(size_t index = begin; index < end; index++)
        {
            ranks[this->starts[index]] = static_cast<quint32>(begin);
        }
        begin = end;
    }

    for(size_t length = 2; length < this->size; length *= 2)
    {
        // Moving back by length gives the order by the second half. Then sort by the first half, and keep equal ones in order.
        for(size_t index = 0; index < this->size; index++)
        {
            places[index] = static_cast<quint32>(index); // the next free place of the group that starts here
        }
        for(size_t index = 0; index < this->size; index++)
        {
            const size_t start = this->starts[index] >= length ? this->starts[index] - length : this->starts[index] + this->size - length;
            next[places[ranks[start]]++] = static_cast<quint32>(start);
        }
        std::swap(this->starts, next);

        // Two rotations stay in one group only if both halves are equal.
        const auto getSecondRank = [&](quint32 start)
        {
            const size_t second = start + length < this->size ? start + length : start + length - this->size;
            return ranks[second];
        };
        bool hasGroups = false;
        quint32 rank = 0;
        for(size_t index = 0; index < this->size; index++)
        {
            const quint32 start = this->starts[index];
            const bool isEqual = index > 0 && ranks[start] == ranks[this->starts[index - 1]] && getSecondRank(start) == getSecondRank(this->starts[index - 1]);
            rank = isEqual ? rank : static_cast<quint32>(index);
            hasGroups = hasGroups || isEqual;
            next[start] = rank;
        }
        std::swap(ranks, next);
        if(!hasGroups)
        {
            break;
        }
    }
}

}
