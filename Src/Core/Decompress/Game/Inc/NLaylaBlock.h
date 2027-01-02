#pragma once

#include <QtTypes>

namespace NoAdZip
{

// CRILAYLA, the packing of files in games with tools from CRI. Everything is stored from the end to the start.
class NLaylaBlock final
{
public:
    static constexpr std::string_view MARK{ "CRILAYLA" };
    static constexpr size_t HEADER_SIZE = 16;
    static constexpr size_t PLAIN_SIZE = 256; // The first bytes of the file are not packed.
    static constexpr size_t MIN_MATCH = 3;
    static constexpr unsigned DISTANCE_BITS = 13;
    // How many bits each part of a length has. A part that is full is followed by the next one, and the last one can repeat.
    static constexpr std::array<unsigned, 5> LENGTH_BITS{ 2, 3, 5, 8, 8 };

    NLaylaBlock() = delete;

    // Throws DAMAGED.
    [[nodiscard]] static std::vector<quint8> Unpack(std::span<const quint8> packed);
};

}
