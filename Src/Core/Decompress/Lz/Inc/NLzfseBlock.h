#pragma once

#include <QtTypes>

namespace NoAdZip
{

// LZFSE and LZVN, the methods of Apple for disk images and packed files. They unpack from memory to memory.
class NLzfseBlock final
{
public:
    NLzfseBlock() = delete;

    // Fills out completely. Throws DAMAGED if there is less data.
    static void Unpack(std::span<const quint8> packed, std::span<quint8> out);
    // Unpacks the next of the blocks to out from pos on, and moves pos. Matches can reach into the data before it.
    // Returns the packed size, or 0 at the end mark.
    [[nodiscard]] static size_t UnpackBlock(std::span<const quint8> packed, std::span<quint8> out, size_t& pos);
    // Fills out from start on. Matches can reach into the data before start.
    static void UnpackLzvn(std::span<const quint8> packed, std::span<quint8> out, size_t start = 0);
};

}
