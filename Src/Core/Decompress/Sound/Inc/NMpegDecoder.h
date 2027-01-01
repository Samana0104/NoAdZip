#pragma once

#include "NMpegFilter.h"
#include "NPacketDecoder.h"

namespace NoAdZip
{

// Unpacks the frames of MP3, and of its older relatives MP1 and MP2
class NMpegDecoder final : public NPacketDecoder
{
public:
    static constexpr size_t MAX_BORROWED = 511; // bytes of earlier frames that an MP3 frame can use

    explicit NMpegDecoder(unsigned channelCount);
    ~NMpegDecoder() override;

    // frame: the whole frame with its head. The samples have 16 bits.
    void Decode(std::span<const quint8> frame, NSampleSource::NSamples& out) override;

private:
    struct NState;

    unsigned channelCount;
    std::unique_ptr<NState> state;
};

}
