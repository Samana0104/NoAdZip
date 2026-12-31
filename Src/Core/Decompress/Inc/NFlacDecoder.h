#pragma once

#include "NFlacFrame.h"

namespace NoAdZip
{

// The frames of a FLAC file, one after another, without the blocks at the start of the file
class NFlacDecoder final : public NSampleSource
{
public:
    // count: of samples in each channel, or nullopt to read until the data ends
    NFlacDecoder(NSourcePtr source, const NSoundFormat& format, std::optional<quint64> count);

protected:
    void ReadSamples(NSamples& samples) override;

private:
    // Remembers the packed bytes, because the checksum of a frame comes after it.
    class NKeptSource;

    NKeptSource* kept; // belongs to input
    NInputPtr input;
    NMsbBitReader bits;
    NFlacFrame frame;
    std::optional<quint64> count;
};

}
