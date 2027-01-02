#pragma once

#include "NPacketDecoder.h"

namespace NoAdZip
{

// Sound where each sample is a step from the one before it, with 4 bits for a sample (IMA ADPCM). In games a block has 36 bytes for each
// channel: the first sample, the size of the steps, and the steps.
class NStepDecoder final : public NPacketDecoder
{
public:
    static constexpr size_t PART_SIZE = 36; // of a block, for one channel
    static constexpr quint32 COUNT = 64;    // samples in a block

    // run: how many bytes of a channel stay together
    NStepDecoder(unsigned channels, size_t run);

    void Decode(std::span<const quint8> packet, NSampleSource::NSamples& out) override;

    static constexpr int LAST_STEP = 88;
    // The size of a step. index: up to LAST_STEP
    [[nodiscard]] static int GetStep(int index);

private:
    unsigned channels;
    size_t run;
};

}
