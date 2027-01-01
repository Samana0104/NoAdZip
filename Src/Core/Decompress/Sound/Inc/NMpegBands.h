#pragma once

#include <QtTypes>

namespace NoAdZip
{

// The bands of the spectrum of MP3, in the order of its numbers: first the long ones, then three of each short one
struct NMpegBands
{
    static constexpr size_t WINDOW_COUNT = 3; // of a short block

    // A group of neighbors with the same factor
    struct NBand
    {
        size_t start = 0;
        size_t size = 0;
        quint8 window = 0; // of a short block
    };

    std::vector<NBand> bands;
    size_t longCount = 0;

    // table: of NMpegHead::GetTableIndex. isMixed: for short blocks that start with long bands
    [[nodiscard]] static const NMpegBands& Get(size_t table, bool isShort, bool isMixed);
};

}
