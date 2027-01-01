#pragma once

#include "NPrefixCode.h"

namespace NoAdZip
{

// The tables of MP3, for both the packing and the unpacking
class NMpegTables final
{
public:
    static constexpr size_t RATE_COUNT = 8;
    static constexpr size_t LONG_BANDS = 22;
    static constexpr size_t SHORT_BANDS = 13;
    static constexpr size_t PAIR_TABLE_COUNT = 32;

    // How many neighbors share a factor. For NMpegHead::GetTableIndex
    static constexpr std::array<std::array<quint8, LONG_BANDS>, RATE_COUNT> LONG_SIZES{ { { 6, 6, 6, 6, 6, 6, 8, 10, 12, 14, 16, 20, 24, 28, 32, 38, 46, 52, 60, 68, 58, 54 },
                                                                                          { 12, 12, 12, 12, 12, 12, 16, 20, 24, 28, 32, 40, 48, 56, 64, 76, 90, 2, 2, 2, 2, 2 },
                                                                                          { 6, 6, 6, 6, 6, 6, 8, 10, 12, 14, 16, 20, 24, 28, 32, 38, 46, 52, 60, 68, 58, 54 },
                                                                                          { 6, 6, 6, 6, 6, 6, 8, 10, 12, 14, 16, 18, 22, 26, 32, 38, 46, 54, 62, 70, 76, 36 },
                                                                                          { 6, 6, 6, 6, 6, 6, 8, 10, 12, 14, 16, 20, 24, 28, 32, 38, 46, 52, 60, 68, 58, 54 },
                                                                                          { 4, 4, 4, 4, 4, 4, 6, 6, 8, 8, 10, 12, 16, 20, 24, 28, 34, 42, 50, 54, 76, 158 },
                                                                                          { 4, 4, 4, 4, 4, 4, 6, 6, 6, 8, 10, 12, 16, 18, 22, 28, 34, 40, 46, 54, 54, 192 },
                                                                                          { 4, 4, 4, 4, 4, 4, 6, 6, 8, 10, 12, 16, 20, 24, 30, 38, 46, 56, 68, 84, 102, 26 } } };
    static constexpr std::array<std::array<quint8, SHORT_BANDS>, RATE_COUNT> SHORT_SIZES{ { { 4, 4, 4, 6, 8, 10, 12, 14, 18, 24, 30, 40, 18 },
                                                                                            { 8, 8, 8, 12, 16, 20, 24, 28, 36, 2, 2, 2, 26 },
                                                                                            { 4, 4, 4, 6, 6, 8, 10, 14, 18, 26, 32, 42, 18 },
                                                                                            { 4, 4, 4, 6, 8, 10, 12, 14, 18, 24, 32, 44, 12 },
                                                                                            { 4, 4, 4, 6, 8, 10, 12, 14, 18, 24, 30, 40, 18 },
                                                                                            { 4, 4, 4, 4, 6, 8, 10, 12, 14, 18, 22, 30, 56 },
                                                                                            { 4, 4, 4, 4, 6, 6, 10, 12, 14, 16, 20, 26, 66 },
                                                                                            { 4, 4, 4, 4, 6, 8, 12, 16, 20, 26, 34, 42, 12 } } };
    // How many bits the numbers from 15 on add
    static constexpr std::array<quint8, PAIR_TABLE_COUNT> MORE_BITS{ 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 6, 8, 10, 13, 4, 5, 6, 7, 8, 9, 11, 13 };
    // What the highest bands get on top of their factors
    static constexpr std::array<quint8, LONG_BANDS> RAISED{ 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 3, 3, 3, 2, 0 };
    // The sizes of the two kinds of factors in MPEG 1
    static constexpr std::array<std::pair<quint8, quint8>, 16> FACTOR_BITS{ { { 0, 0 }, { 0, 1 }, { 0, 2 }, { 0, 3 }, { 3, 0 }, { 1, 1 }, { 1, 2 }, { 1, 3 }, { 2, 1 }, { 2, 2 }, { 2, 3 }, { 3, 1 }, { 3, 2 }, { 3, 3 }, { 4, 2 }, { 4, 3 } } };

    NMpegTables() = delete;

    // The code of two numbers up to 15. Tables 0, 4, and 14 do not exist.
    [[nodiscard]] static const NPrefixCode& GetPairs(size_t table);
    // The code of four numbers up to 1. The first one is the highest bit.
    [[nodiscard]] static const NPrefixCode& GetQuads(bool isPlain);
    // For the filter that splits the sound into 32 bands
    [[nodiscard]] static const std::array<float, 512>& GetWindow();
};

}
