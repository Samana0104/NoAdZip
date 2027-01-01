#pragma once

#include "NPrefixCode.h"

namespace NoAdZip
{

// The tables for the high tones and the stereo of HE-AAC
class NBandTables final
{
public:
    using NComplex = std::complex<float>;

    // What a code stands for
    enum NKind : quint8
    {
        LEVEL = 0, // how loud a band is
        BALANCE,   // how loud it is on the left
        COARSE_LEVEL,
        COARSE_BALANCE,
        NOISE,
        NOISE_BALANCE,
        PLACE, // between the speakers
        FINE_PLACE,
        LIKENESS,   // of both channels
        TURN,       // between both channels
        WHOLE_TURN, // of both channels together
        KIND_COUNT
    };
    struct NBook
    {
        NPrefixCode code;
        int lowest = 0; // what symbol 0 stands for
    };

    static constexpr size_t WINDOW_SIZE = 640;
    static constexpr size_t NOISE_SIZE = 512;

    NBandTables() = delete;

    // isTime: the difference to the time before, and not to the band below
    [[nodiscard]] static const NBook& GetBook(NKind kind, bool isTime);
    [[nodiscard]] static std::span<const float> GetWindow();
    [[nodiscard]] static std::span<const NComplex> GetNoise();
};

}
