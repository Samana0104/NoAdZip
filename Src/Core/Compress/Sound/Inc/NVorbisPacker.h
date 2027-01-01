#pragma once

#include "NHearing.h"
#include "NVorbisBooks.h"

namespace NoAdZip
{

class NCosineTransform;

// Packs sound into the packets of Vorbis. A run of packets can be packed without the ones before it, so several threads can use one packer.
// The first sample of the sound is in the middle of the first block, which is always a long one.
class NVorbisPacker final
{
public:
    // order: the place in the file for each channel of the samples. bitrate: in 1000 bits for each second
    NVorbisPacker(quint32 rate, std::vector<size_t> order, quint32 bitrate);

    // Samples of each channel between two long blocks. Behind the last frame, a run needs as many of them again.
    [[nodiscard]] size_t GetFrameSize() const;
    // Samples that a run needs in front of its first frame
    [[nodiscard]] size_t GetBefore() const;
    [[nodiscard]] const NVorbisBooks& GetBooks() const;
    // The samples that a packet is made of
    [[nodiscard]] size_t GetBlockSize(std::span<const quint8> packet) const;

    // samples: left, right, left, ... with the ones before and after the frames. A frame is a long block, or several short ones.
    [[nodiscard]] std::vector<std::vector<quint8>> Pack(std::span<const float> samples, quint64 firstFrame, size_t frameCount) const;

private:
    class NRun;

    // What is known about a kind of block
    struct NScale
    {
        NScale(const NVorbisBooks::NSize& size, quint32 rate, double tone);

        const NVorbisBooks::NSize* size;
        size_t limit;              // of the values. Higher tones are left out, so that the lower ones get their bits.
        NHearing hearing;          // with a band around each point
        std::vector<size_t> bands; // of the points in the order of the list
    };

    std::vector<size_t> order;
    NVorbisBooks books;
    double frameBits;           // for each long block, if all had the same size
    std::vector<NScale> scales; // short and long
    std::vector<std::shared_ptr<const NCosineTransform>> transforms;
};

}
