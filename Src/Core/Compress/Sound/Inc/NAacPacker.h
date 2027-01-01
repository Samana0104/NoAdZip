#pragma once

#include "NAacSetup.h"
#include "NHearing.h"

namespace NoAdZip
{

// Packs sound into the packets of AAC. A run of packets can be packed without the ones before it, so several threads can use one packer.
class NAacPacker final
{
public:
    static constexpr size_t FRAME_SIZE = 1024;
    static constexpr quint32 DELAY = FRAME_SIZE; // the first packet only prepares the decoder
    // Samples in front of the first packet and behind the last one that a run also needs
    static constexpr size_t BEFORE = 2 * FRAME_SIZE;
    static constexpr size_t AFTER = FRAME_SIZE;

    // A layout that the packets can have
    struct NLayout
    {
        quint8 number = 0;
        NAacSetup setup;
        std::vector<std::optional<size_t>> sources; // the channel of the sound for each one of the layout
    };

    // Finds a layout with all speakers of the sound. Some channels can stay silent. maxNumber: the highest one that the file can name
    [[nodiscard]] static std::optional<NLayout> FindLayout(quint32 speakers, quint8 maxNumber);

    // channelCount: of the samples. bitrate: in 1000 bits for each second
    NAacPacker(NLayout layout, quint32 rate, size_t channelCount, quint32 bitrate);

    // samples: left, right, left, ... with the ones before and after the packets
    [[nodiscard]] std::vector<std::vector<quint8>> Pack(std::span<const float> samples, size_t frameCount) const;
    // What the decoder has to know before the first packet
    [[nodiscard]] QByteArray MakeSetup() const;

private:
    class NRun;

    NLayout layout;
    size_t rateIndex;
    size_t channelCount;
    size_t frameBits; // for each packet, if all had the same size
    size_t limit;     // of the values. Higher tones are left out, so that the lower ones get their bits.
    size_t shortLimit;
    NHearing longHearing;
    NHearing shortHearing;
};

}
