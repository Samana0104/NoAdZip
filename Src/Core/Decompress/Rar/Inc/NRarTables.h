#pragma once

#include <QtTypes>

namespace NoAdZip
{

struct NRarRange
{
    quint32 base = 0;
    quint32 extraBits = 0;
};

// What the numbers of a match stand for in RAR 2 and 3
class NRarTables final
{
public:
    NRarTables() = delete;

    static constexpr size_t LENGTH_SYMBOLS = 28;
    static constexpr size_t DISTANCE_SYMBOLS = 60; // RAR 2 uses the first 48
    static constexpr size_t SHORT_SYMBOLS = 8;

    static constexpr std::array<NRarRange, LENGTH_SYMBOLS> LENGTHS = []
    {
        std::array<NRarRange, LENGTH_SYMBOLS> ranges{};
        quint32 base = 0;
        for(size_t symbol = 0; symbol < ranges.size(); symbol++)
        {
            ranges[symbol] = { base, symbol < 8 ? 0 : static_cast<quint32>(symbol / 4 - 1) };
            base += 1U << ranges[symbol].extraBits;
        }
        return ranges;
    }();

    static constexpr std::array<NRarRange, DISTANCE_SYMBOLS> DISTANCES = []
    {
        // Two symbols for each number of extra bits, but more at the ends
        constexpr size_t FIRST_WIDE = 34; // from here on 16 bits
        constexpr size_t FIRST_WIDEST = 48;
        std::array<NRarRange, DISTANCE_SYMBOLS> ranges{};
        quint32 base = 0;
        for(size_t symbol = 0; symbol < ranges.size(); symbol++)
        {
            quint32 extraBits = symbol < 4 ? 0 : static_cast<quint32>(symbol / 2 - 1);
            extraBits = symbol >= FIRST_WIDE ? 16 : extraBits;
            extraBits = symbol >= FIRST_WIDEST ? 18 : extraBits;
            ranges[symbol] = { base, extraBits };
            base += 1U << extraBits;
        }
        return ranges;
    }();

    // For matches of two bytes
    static constexpr std::array<NRarRange, SHORT_SYMBOLS> SHORT_DISTANCES{ { { 0, 2 }, { 4, 2 }, { 8, 3 }, { 16, 4 }, { 32, 5 }, { 64, 6 }, { 128, 6 }, { 192, 6 } } };
};

static_assert(NRarTables::LENGTHS.back().base == 224);

}
