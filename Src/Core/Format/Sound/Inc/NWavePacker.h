#pragma once

#include "NArchiveWriter.h"
#include "NWaveReader.h"

namespace NoAdZip
{

class NSoundInput;

// Packs a sound in runs of frames on several threads, for codecs that lose a part of the sound. Each run also gets the samples around it.
class NWavePacker final
{
public:
    struct NPlan
    {
        size_t frameSize = 0; // samples of each channel
        quint64 frameCount = 0;
        size_t framesInRun = 0;
        size_t lead = 0;   // zeros between the start of the first frame and the sound
        size_t before = 0; // samples in front of a run that it also needs
        size_t after = 0;
    };
    using NPackets = std::vector<std::vector<quint8>>;
    // Runs on several threads at once.
    using NPack = std::function<NPackets(std::span<const float> samples, quint64 firstFrame, size_t frameCount)>;
    // Gets the packets of all runs in their order.
    using NWrite = std::function<void(NPackets&& packets)>;

    NWavePacker() = delete;

    static void Run(NWaveReader& reader, const NPlan& plan, const NPack& pack, const NWrite& write);

    // A place for the bit rate, and the one that the user wants in 1000 bits for each second, or 0
    [[nodiscard]] static NPackSlot GetRateSlot(const std::vector<quint32>& rates);
    [[nodiscard]] static quint32 GetBitrate(const NPackJob& job);
    // A good one for the level
    [[nodiscard]] static quint32 GetUsualBitrate(NPackLevel level, size_t channels, quint32 rate);
};

}
