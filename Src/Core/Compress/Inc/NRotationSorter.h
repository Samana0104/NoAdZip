#pragma once

#include <QtTypes>

namespace NoAdZip
{

// Sorts all rotations of a block, which is the main work of BZip2 (Burrows-Wheeler transform).
class NRotationSorter final
{
public:
    // Returns where the rotations start, in sorted order.
    [[nodiscard]] const std::vector<quint32>& Sort(std::span<const quint8> data);

private:
    struct NItem
    {
        quint64 key; // the next 8 bytes
        quint32 start;
    };

    // Sorts by the first two bytes. Fast.
    void SortBuckets();
    // Sorts rotations that are equal up to depth. Returns false if this takes too long.
    [[nodiscard]] bool SortGroup(std::span<quint32> group, size_t depth);
    static void SortFew(std::span<NItem> items);
    // Doubles the sorted length in each round. The time does not depend on the data.
    void SortByDoubling();

    [[nodiscard]] quint64 GetKey(quint32 start, size_t depth) const;

    std::vector<quint8> bytes; // the block, followed by its start
    size_t size = 0;
    std::vector<quint32> starts;
    std::vector<quint32> bucketEnds; // by the first two bytes
    std::vector<NItem> items;
    size_t leftWork = 0;
};

}
