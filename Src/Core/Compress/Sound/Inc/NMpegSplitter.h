#pragma once

#include "NMpegFilter.h"

namespace NoAdZip
{

// The opposite of NMpegBandFilter and NMpegHybridFilter: turns sound into the spectrum that MP3 stores. Works on a whole piece of sound.
class NMpegSplitter final
{
public:
    using NGranule = NMpegHybridFilter::NGranule;
    using NBlockKind = NMpegHybridFilter::NBlockKind;

    static constexpr size_t HISTORY = 480; // samples in front of a time slot that it also needs

    // samples: of one channel, with the history of the first slot in front
    explicit NMpegSplitter(std::span<const float> samples);

    // The spectrum of two granules: the one that starts at this slot, and the one behind it
    [[nodiscard]] NGranule GetSpectrum(size_t firstSlot, NBlockKind kind) const;

private:
    std::vector<std::array<float, NMpegHead::BAND_COUNT>> times; // one value of each band
};

}
