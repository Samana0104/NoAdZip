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
    // hasRuns: allows the code for long runs of zeros that the Linux kernel added
    [[nodiscard]] static size_t Unpack(std::span<const quint8> packed, std::span<quint8> out, bool hasRuns = false);
};

}
