#pragma once

#include <QtTypes>

namespace NoAdZip
{

// Blocks of LZMS, which newer WIM images and ESD files use. Each block stands on its own.
class NLzmsBlock final
{
public:
    static constexpr size_t MAX_SIZE = 1024 * 1024 * 1024; // of the unpacked data

    NLzmsBlock() = delete;

    // Fills out. Throws DAMAGED if there is not enough data.
    static void Unpack(std::span<const quint8> packed, std::span<quint8> out);
};

}
