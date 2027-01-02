#pragma once

#include <QtTypes>

namespace NoAdZip
{

// Numbers that the methods of StuffIt share with the program that made them
class NStuffItTables final
{
public:
    static constexpr size_t SYMBOLS = 321;
    static constexpr size_t META_SYMBOLS = 37;
    static constexpr size_t RANDOM_COUNT = 256;

    // The code for the lengths of other codes. It starts at the lowest bit and has no order.
    static constexpr std::array<quint16, META_SYMBOLS> META_CODES{ 0x5D8, 0x58, 0x40, 0xC0, 0x0, 0x78, 0x2B, 0x14, 0xC, 0x1C, 0x1B, 0xB, 0x10, 0x20, 0x38, 0x18, 0xD8, 0xBD8, 0x180, 0x680, 0x380, 0xF80, 0x780, 0x480, 0x80, 0x280, 0x3D8, 0xFD8, 0x7D8, 0x9D8, 0x1D8, 0x4, 0x1, 0x2, 0x7, 0x3, 0x8 };
    static constexpr std::array<quint8, META_SYMBOLS> META_LENGTHS{ 11, 8, 8, 8, 8, 7, 6, 5, 5, 5, 5, 6, 5, 6, 7, 7, 9, 12, 10, 11, 11, 12, 12, 11, 11, 11, 12, 12, 12, 12, 12, 5, 2, 2, 3, 4, 5 };

    // The lengths of a code that files can name by a number
    struct NCodeSet
    {
        std::span<const quint8> afterBytes;
        std::span<const quint8> afterMatches;
        std::span<const quint8> offsets;
    };

    NStuffItTables() = delete;

    // number: 1 to 5. Throws DAMAGED for others.
    [[nodiscard]] static NCodeSet GetCodeSet(size_t number);
    // The gaps between the bytes that method 15 changes
    [[nodiscard]] static const std::array<quint16, RANDOM_COUNT>& GetRandomGaps();
};

}
