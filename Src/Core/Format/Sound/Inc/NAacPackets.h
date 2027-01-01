#pragma once

#include "NAacPacker.h"
#include "NArchiveWriter.h"
#include "NFileWriter.h"

namespace NoAdZip
{

class NSoundInput;

// Packs a sound into the packets of AAC, for the files that can hold them
class NAacPackets final
{
public:
    // Returns what stands in front of a packet.
    using NMakeHead = std::function<std::vector<quint8>(size_t size)>;

    // maxLayout: the highest number of a layout that the file can name
    NAacPackets(const NPackJob& job, const NSoundInput& sound, quint8 maxLayout);

    // Returns the sizes of the packets.
    [[nodiscard]] std::vector<quint32> Write(NFileWriter& out, const NMakeHead& makeHead) const;

    [[nodiscard]] const NAacPacker::NLayout& GetLayout() const;
    [[nodiscard]] quint32 GetRate() const;
    [[nodiscard]] quint32 GetBitrate() const; // in 1000 bits
    // Samples of each channel, without the ones that only prepare the decoder
    [[nodiscard]] quint64 GetCount() const;
    [[nodiscard]] QByteArray MakeSetup() const;
    [[nodiscard]] static NPackSlot GetRateSlot();

private:
    const NSoundInput* sound;
    NAacPacker::NLayout layout;
    unsigned channels = 0; // that are read from the sound
    quint32 rate = 0;
    quint32 bitrate = 0;
    quint64 count = 0;
};

}
