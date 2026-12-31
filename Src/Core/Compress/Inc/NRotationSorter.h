#pragma once

#include <QtTypes>

namespace NoAdZip
{

// Sorts all rotations of a block, which is the main work of BZip2 (Burrows-Wheeler transform).
// The time does not depend on the data.
class NRotationSorter final
{
public:
    // Returns where the rotations start, in sorted order.
    [[nodiscard]] const std::vector<qint32>& Sort(std::span<const quint8> data);

private:
    std::vector<quint8> bytes;
    std::vector<qint32> starts;
};

}
