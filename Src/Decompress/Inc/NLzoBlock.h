#pragma once

#include <QtTypes>

namespace NoAdZip
{

// Blocks of LZO1X, the kind of LZO that lzop and SquashFS use
class NLzoBlock final
{
public:
    NLzoBlock() = delete;

    // Returns the size of the unpacked data. Throws DAMAGED if it does not fit in out.
    [[nodiscard]] static size_t Unpack(std::span<const quint8> packed, std::span<quint8> out);
};

}
