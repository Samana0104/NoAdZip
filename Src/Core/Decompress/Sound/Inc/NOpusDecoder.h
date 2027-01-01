#pragma once

#include "NOpusStream.h"
#include "NPacketDecoder.h"

namespace NoAdZip
{

// Sound of Opus. A packet has one part for each stream, and a stream has one or two channels.
class NOpusDecoder final : public NPacketDecoder
{
public:
    // What the first packet of a file says
    struct NHead
    {
        static constexpr quint8 SILENT = 255;

        unsigned channels = 2;
        quint32 skip = 0; // samples at the start that are not a part of the sound
        float gain = 1;
        size_t streamCount = 1;
        size_t pairCount = 1;       // The first streams have two channels.
        std::vector<quint8> places; // for each channel, the one of the streams
        bool hasSpeakers = true;    // The channels have the usual order.

        [[nodiscard]] static std::optional<NHead> Read(std::span<const quint8> packet);
    };

    explicit NOpusDecoder(NHead head);

    void Decode(std::span<const quint8> packet, NSampleSource::NSamples& out) override;

private:
    NHead head;
    std::vector<size_t> order;
    std::vector<NOpusStream> streams;
};

}
