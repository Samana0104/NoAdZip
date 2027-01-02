#pragma once

#include <QtTypes>

namespace NoAdZip
{

// What the decoder and the encoder of Brotli share
constexpr size_t BROTLI_LITERALS = 256;
constexpr size_t BROTLI_COMMANDS = 704;
constexpr size_t BROTLI_COUNTS = 26;
constexpr size_t BROTLI_LITERAL_CONTEXTS = 64;
constexpr size_t BROTLI_DISTANCE_CONTEXTS = 4;
constexpr quint32 BROTLI_NEAR_DISTANCES = 16; // distances near one of the last four
constexpr quint8 BROTLI_REPEAT_LAST = 16;     // in the lengths of a code
constexpr quint8 BROTLI_REPEAT_ZERO = 17;

// The order of the lengths for the code of the lengths
constexpr std::array<quint8, 18> BROTLI_ORDER{ 1, 2, 3, 4, 0, 5, 17, 6, 16, 7, 8, 9, 10, 11, 12, 13, 14, 15 };

struct NBrotliRange
{
    quint32 base = 0;
    unsigned extraBits = 0;
};

// Each range starts where the one before ends.
template <size_t SIZE>
constexpr std::array<NBrotliRange, SIZE> MakeBrotliRanges(quint32 first, const std::array<quint8, SIZE>& extraBits)
{
    std::array<NBrotliRange, SIZE> ranges{};
    for(size_t index = 0; index < SIZE; index++)
    {
        ranges[index] = { first, extraBits[index] };
        first += 1U << extraBits[index];
    }
    return ranges;
}

constexpr std::array BROTLI_INSERT_RANGES = MakeBrotliRanges<24>(0, { 0, 0, 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 7, 8, 9, 10, 12, 14, 24 });
constexpr std::array BROTLI_COPY_RANGES = MakeBrotliRanges<24>(2, { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 7, 8, 9, 10, 24 });

// The lookup tables for contexts, from section 7.1
constexpr std::array<quint8, 128> BROTLI_TEXT_CONTEXTS{
    0, 0, 0, 0, 0, 0, 0, 0, 0, 4, 4, 0, 0, 4, 0, 0,                 //
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,                 //
    8, 12, 16, 12, 12, 20, 12, 16, 24, 28, 12, 12, 32, 12, 36, 12,  //
    44, 44, 44, 44, 44, 44, 44, 44, 44, 44, 32, 32, 24, 40, 28, 12, //
    12, 48, 52, 52, 52, 48, 52, 52, 52, 48, 52, 52, 52, 52, 52, 48, //
    52, 52, 52, 52, 52, 48, 52, 52, 52, 52, 52, 24, 12, 28, 12, 12, //
    12, 56, 60, 60, 60, 56, 60, 60, 60, 56, 60, 60, 60, 60, 60, 56, //
    60, 60, 60, 60, 60, 56, 60, 60, 60, 60, 60, 24, 12, 28, 12, 0
};

// For the last byte in a text. Bytes from 128 on belong to letters outside of ASCII.
constexpr std::array<quint8, 256> BROTLI_LAST_TEXT = []
{
    std::array<quint8, 256> table{};
    for(size_t value = 0; value < table.size(); value++)
    {
        const auto high = static_cast<quint8>(value >= 0xC0 ? 2 : 0);
        table[value] = value < BROTLI_TEXT_CONTEXTS.size() ? BROTLI_TEXT_CONTEXTS[value] : static_cast<quint8>((value & 1) | high);
    }
    return table;
}();

// For the byte before the last one
constexpr std::array<quint8, 256> BROTLI_SECOND_TEXT = []
{
    std::array<quint8, 256> table{};
    for(size_t value = 0; value < table.size(); value++)
    {
        quint8 kind = 0;
        if(value >= 'a' && value <= 'z')
        {
            kind = 3;
        }
        else if((value >= 'A' && value <= 'Z') || (value >= '0' && value <= '9') || value >= 0xE0)
        {
            kind = 2;
        }
        else if(value > ' ' && value < 0x7F)
        {
            kind = 1;
        }
        table[value] = kind;
    }
    return table;
}();

}
