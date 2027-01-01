#pragma once

#include "NPrefixCode.h"

namespace NoAdZip
{

// The tables of AAC, for both the packing and the unpacking
class NAacTables final
{
public:
    static constexpr size_t FRAME_SIZE = 1024; // samples of each channel, and values of its spectrum
    static constexpr size_t SHORT_SIZE = 128;
    static constexpr size_t SHORT_COUNT = 8;
    static constexpr size_t RATE_COUNT = 13;
    static constexpr size_t MAX_BANDS = 51;

    // The books that can code values. Each of them has two or four values for a code.
    enum NBook : quint8
    {
        ZERO = 0,
        FIRST_PAIR = 5,
        LARGE = 11, // 16 stands for more bits
        NOISE = 13,
        OPPOSITE_PLACE = 14, // places between the speakers, for the right channel
        PLACE = 15
    };
    static constexpr int FACTOR_ZERO = 60; // the symbol for a factor that stays the same

    static constexpr std::array<quint32, RATE_COUNT> RATES{ 96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350 };
    // What the numbers of the books stand for: how many values each digit has, and the value of its zero
    struct NDigits
    {
        quint8 count = 0;
        qint8 lowest = 0; // less than 0 if the sign is a part of the code
    };
    static constexpr std::array<NDigits, 12> DIGITS{ { { 0, 0 }, { 3, -1 }, { 3, -1 }, { 3, 0 }, { 3, 0 }, { 9, -4 }, { 9, -4 }, { 8, 0 }, { 8, 0 }, { 13, 0 }, { 13, 0 }, { 17, 0 } } };

    NAacTables() = delete;

    // book: 1 to 11
    [[nodiscard]] static const NPrefixCode& GetBook(size_t book);
    [[nodiscard]] static const NPrefixCode& GetFactorBook();
    // Where the bands start, and the end of the last one
    [[nodiscard]] static std::span<const quint16> GetBands(size_t rateIndex, bool isShort);
    // The highest band that the filters over the spectrum can reach
    [[nodiscard]] static size_t GetFilterBands(size_t rateIndex, bool isShort);
    // The highest band that can be predicted in the main profile
    [[nodiscard]] static size_t GetPredictedBands(size_t rateIndex);
    // The rising half of a window. isKaiser: one of the two shapes
    [[nodiscard]] static std::span<const float> GetWindow(bool isShort, bool isKaiser);
};

}
