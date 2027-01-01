#pragma once

#include "NHearing.h"
#include "NMpegBands.h"
#include "NMpegSplitter.h"

namespace NoAdZip
{

// Packs sound into the frames of MP3. All frames have the same number of bits for each second. A run of frames can be packed without
// the ones before it, so several threads can use one packer.
class NMpegPacker final
{
public:
    // Samples in front of the first frame and behind the last one that a run also needs
    static constexpr size_t BEFORE = NMpegSplitter::HISTORY + 2 * NMpegHead::GRANULE_SIZE;
    static constexpr size_t AFTER = NMpegHead::GRANULE_SIZE;
    static constexpr quint32 DELAY = NMpegHead::GRANULE_SIZE; // of the first sample, without what every decoder adds
    static constexpr quint32 DECODER_DELAY = 529;
    // How much later than the first frame the sound starts, so that the delay is right
    static constexpr size_t LEAD = DELAY + DECODER_DELAY - NMpegHead::GRANULE_SIZE - NMpegSplitter::HISTORY - 1;

    // head: with the rate, the bit rate, and JOINT or MONO
    explicit NMpegPacker(const NMpegHead& head);

    // samples: left, right, left, ... with the ones before and after the frames
    [[nodiscard]] std::vector<std::vector<quint8>> Pack(std::span<const float> samples, quint64 firstFrame, size_t frameCount) const;
    // The head of a frame. Some are a byte longer, so that the bit rate is right.
    [[nodiscard]] NMpegHead GetHead(quint64 frame) const;

private:
    class NRun;

    NMpegHead head;
    NHearing longHearing;
    NHearing shortHearing;
    size_t limit = 0; // of the values. Higher tones are left out, so that the lower ones get their bits.
};

}
