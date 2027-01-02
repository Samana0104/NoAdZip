#pragma once

#include "NPacketDecoder.h"

namespace NoAdZip
{

// The simple codec of FMOD, a library for sound in games (FADPCM). Each sample is guessed from the two before it, and 4 bits hold the
// difference. A block has 140 bytes for each channel.
class NFmodDecoder final : public NPacketDecoder
{
public:
    static constexpr size_t PART_SIZE = 140; // of a block, for one channel
    static constexpr quint32 COUNT = 256;    // samples in a block

    explicit NFmodDecoder(unsigned channels);

    void Decode(std::span<const quint8> packet, NSampleSource::NSamples& out) override;

private:
    unsigned channels;
};

}
