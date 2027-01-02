#pragma once

#include <QtTypes>

namespace NoAdZip
{

// The packing of Spike Chunsoft in the games of Danganronpa: bytes, and pairs of a length and a distance
class NSpikeBlock final
{
public:
    static constexpr size_t WINDOW = 1024;
    static constexpr size_t MIN_MATCH = 2;
    static constexpr size_t MAX_MATCH = 65;
    static constexpr unsigned DISTANCE_BITS = 10;

    NSpikeBlock() = delete;

    // Throws DAMAGED.
    [[nodiscard]] static std::vector<quint8> Unpack(std::span<const quint8> packed, size_t size);
};

}
