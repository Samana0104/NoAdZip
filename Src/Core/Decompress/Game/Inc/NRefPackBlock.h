#pragma once

#include <QtTypes>

namespace NoAdZip
{

// RefPack (also called QFS), the packing in games of Electronic Arts and Maxis
class NRefPackBlock final
{
public:
    NRefPackBlock() = delete;

    // True if the data starts like a packed file
    [[nodiscard]] static bool IsPacked(std::span<const quint8> data);
    // Throws DAMAGED, or TOO_LARGE if the header tells a larger size than maxSize.
    [[nodiscard]] static std::vector<quint8> Unpack(std::span<const quint8> packed, size_t maxSize);
};

}
