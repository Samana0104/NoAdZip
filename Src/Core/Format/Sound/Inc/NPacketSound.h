#pragma once

#include "NByteSource.h"
#include "NPacketDecoder.h"
#include "NSoundFiles.h"

namespace NoAdZip
{

// Sound that is stored in packets. Several threads unpack it, if a decoder can start in the middle.
struct NPacketSound
{
    NSoundFormat format;
    std::vector<quint32> counts; // samples of each channel that the packets give
    quint64 skip = 0;            // samples at the start that are not a part of the sound
    quint64 count = 0;           // samples of the sound
    std::function<NPacketDecoderPtr()> makeDecoder;
    std::function<QByteArray(size_t index)> read; // has to work on several threads
    // The packet where a new decoder has to start, so that it gives the right samples from this packet on. Empty if it is always
    // the first one.
    std::function<size_t(size_t index)> findStart;

    [[nodiscard]] static NSound MakeSound(NPacketSound sound);
};

}
