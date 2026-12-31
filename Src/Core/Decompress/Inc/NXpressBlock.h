#pragma once

#include <QtTypes>

namespace NoAdZip
{

// Blocks of XPRESS with Huffman codes ([MS-XCA]), which WIM images use. Each block stands on its own.
class NXpressBlock final
{
public:
    static constexpr size_t MAX_SIZE = 64 * 1024; // of the unpacked data

    NXpressBlock() = delete;

    // Fills out. Throws DAMAGED if there is not enough data.
    static void Unpack(std::span<const quint8> packed, std::span<quint8> out);
};

}
