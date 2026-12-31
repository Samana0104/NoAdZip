#pragma once

#include <QtGlobal>

#include "NPackLevel.h"

namespace NoAdZip
{

// Packs a chunk of a WIM image with LZX. The chunks do not depend on each other.
class NLzxBlock final
{
public:
    NLzxBlock() = delete;

    static constexpr size_t MAX_SIZE = 32 * 1024;

    // Returns no bytes if the data does not get smaller.
    [[nodiscard]] static std::vector<quint8> Pack(std::span<const quint8> data, NPackLevel level);
};

}
