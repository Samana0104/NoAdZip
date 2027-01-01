#pragma once

#include "NAacSetup.h"
#include "NPacketDecoder.h"

namespace NoAdZip
{

// Unpacks the packets of AAC, which are blocks of 1024 samples
class NAacDecoder final : public NPacketDecoder
{
public:
    // What a file says about its sound before it is unpacked. The packets can add high tones, and a second channel.
    struct NOutput
    {
        NAacSetup setup;
        bool hasReplication = false; // The rate is twice as high.
        bool hasStereoParts = false; // One channel becomes two.

        [[nodiscard]] NSoundFormat GetFormat() const;
        [[nodiscard]] quint32 GetCount() const; // samples in a packet
    };

    explicit NAacDecoder(const NOutput& output);
    ~NAacDecoder() override;

    // The samples have 16 bits.
    void Decode(std::span<const quint8> packet, NSampleSource::NSamples& out) override;
    // Looks into the first packets for what the setup does not say. Throws UNSUPPORTED.
    [[nodiscard]] static NOutput FindOutput(const NAacSetup& setup, const std::vector<QByteArray>& packets);

private:
    class NState;

    std::unique_ptr<NState> state;
};

}
