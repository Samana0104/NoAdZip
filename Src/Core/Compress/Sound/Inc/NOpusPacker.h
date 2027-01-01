#pragma once

#include <QtTypes>

namespace NoAdZip
{

// Packs sound into the packets of Opus. A run of packets can be packed without the ones before it, so several threads can use one
// packer. The rate is always 48000.
class NOpusPacker final
{
public:
    static constexpr quint32 RATE = 48000;
    static constexpr size_t FRAME_SIZE = 960;
    static constexpr size_t LEAD = 312; // samples in front of the sound, which players leave out
    static constexpr size_t BEFORE = 1; // samples that a run needs in front of its first frame, and behind the last one
    static constexpr size_t AFTER = 120;

    // order: the place in the file for each channel of the samples. rate: of the sound before, because higher tones are missing then.
    // bitrate: in 1000 bits for each second
    NOpusPacker(std::vector<size_t> order, quint32 rate, quint32 bitrate);

    // The first packet of a file
    [[nodiscard]] std::vector<quint8> MakeHead() const;
    // samples: left, right, left, ... with the ones before and after the frames
    [[nodiscard]] std::vector<std::vector<quint8>> Pack(std::span<const float> samples, size_t frameCount) const;

private:
    // One or two channels that are packed together
    struct NStream
    {
        std::vector<size_t> channels; // of the samples
        int bitrate = 0;              // bits for each second
    };

    std::vector<size_t> order;
    quint32 rate;
    std::vector<NStream> streams;
    std::vector<quint8> places; // for each channel in the file, the one of the streams
    size_t pairCount = 0;
};

}
