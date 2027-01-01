#pragma once

#include "NSoundFiles.h"

namespace NoAdZip
{

// The sound of an SACD: single bits that come very fast, instead of samples
struct NDsdSound
{
    static constexpr quint32 FRAMES_IN_SECOND = 75;

    quint32 rate = 0; // bits in a second
    unsigned channels = 0;
    quint64 count = 0; // bytes of each channel
    // Returns a byte of each channel in turn. The first bit is the highest one. start: the number of bytes of each channel to skip
    std::function<NSourcePtr(quint64 start)> open;

    // Bytes of each channel in a frame, the piece that is packed on its own
    [[nodiscard]] size_t GetFrameCount() const
    {
        return this->rate / FRAMES_IN_SECOND / 8;
    }
};

// Shows this sound as DSF files, which most programs can play.
class NDsdFile final
{
public:
    static constexpr unsigned MAX_CHANNELS = 6;

    NDsdFile() = delete;

    // Turns the bits of a byte around. DSF files store them the other way.
    [[nodiscard]] static quint8 Reverse(quint8 byte);
    // Adds one file, or one for each track. name: of the whole sound, without the suffix. The tracks count bytes of each channel.
    // Throws UNSUPPORTED for too many channels.
    static void Add(NPackedReader& reader, const QString& name, const NDsdSound& sound, const std::vector<NSoundTrack>& tracks = {});
    // One such file for the bytes from start to end of each channel
    struct NFile
    {
        quint64 size = 0;
        std::function<NSourcePtr()> open;
    };
    [[nodiscard]] static NFile Make(const NDsdSound& sound, quint64 start, quint64 end);
    // Unpacks frames of DST on several threads. next: returns the next frame, or nothing at the end
    using NNextFrame = std::function<QByteArray()>;
    [[nodiscard]] static NSourcePtr OpenDst(const NDsdSound& sound, NNextFrame next);
};

}
