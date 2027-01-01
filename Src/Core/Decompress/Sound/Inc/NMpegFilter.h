#pragma once

#include "NMpegHead.h"

namespace NoAdZip
{

// Puts the 32 bands of MPEG sound together again. One for each channel
class NMpegBandFilter final
{
public:
    // bands: one value of each band. out: 32 samples, where 1 is the loudest
    void Process(std::span<const float, NMpegHead::BAND_COUNT> bands, std::span<float, NMpegHead::BAND_COUNT> out);

private:
    static constexpr size_t STEP = 64;
    static constexpr size_t SIZE = 16 * STEP;

    std::array<float, SIZE> past{};
    size_t start = 0;
};

// The second split of MP3: turns the 18 values of each band into samples of it. One for each channel
class NMpegHybridFilter final
{
public:
    enum NBlockKind : quint8
    {
        LONG = 0,
        START = 1,
        SHORT = 2,
        STOP = 3
    };
    static constexpr size_t SLOTS = NMpegHead::SLOTS_IN_GRANULE;

    using NGranule = std::array<float, NMpegHead::GRANULE_SIZE>;

    // values: by band. For short blocks the values of the three windows come in turn. longBands: bands at the start that are long in
    // spite of the kind. out: by time slot
    void Process(const NGranule& values, NBlockKind kind, size_t longBands, NGranule& out);
    // The shape of a block. It goes on into the next one.
    [[nodiscard]] static const std::array<float, 2 * SLOTS>& GetWindow(NBlockKind kind);

private:
    std::array<std::array<float, SLOTS>, NMpegHead::BAND_COUNT> rest{}; // that the next granule adds
};

}
