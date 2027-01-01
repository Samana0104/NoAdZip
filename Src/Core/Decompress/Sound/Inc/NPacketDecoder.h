#pragma once

#include "NSampleSource.h"

namespace NoAdZip
{

// Decoders for sound that is stored in packets, and where each packet can use what the ones before it have left
class NPacketDecoder
{
public:
    NPacketDecoder() = default;
    NPacketDecoder(const NPacketDecoder&) = delete;
    NPacketDecoder& operator=(const NPacketDecoder&) = delete;
    virtual ~NPacketDecoder() = default;

    // Appends the samples of the next packet. Damaged packets become silent, or throw NArchiveError.
    virtual void Decode(std::span<const quint8> packet, NSampleSource::NSamples& out) = 0;
};

using NPacketDecoderPtr = std::unique_ptr<NPacketDecoder>;

}
