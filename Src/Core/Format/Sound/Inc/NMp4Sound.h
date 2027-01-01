#pragma once

#include "NFileWriter.h"
#include "NSoundTags.h"

namespace NoAdZip
{

// Builds an MP4 file with one track of sound (.m4a).
class NMp4Sound final
{
public:
    struct NTrack
    {
        QByteArray codec; // the name of its box
        QByteArray setup; // what stands in this box behind the usual fields
        quint32 rate = 0;
        unsigned channels = 0;
        unsigned bits = 16;
        quint32 blockSize = 0;      // samples in a packet
        quint64 count = 0;          // samples to play
        quint32 skipped = 0;        // samples at the start that only prepare the decoder
        std::vector<quint32> sizes; // of the packets
    };

    NMp4Sound() = delete;

    // The start of the file. The packets have to follow.
    static void Begin(NFileWriter& out);
    // Everything that comes behind the packets. cue: a list of tracks, which can be empty
    static void Finish(NFileWriter& out, const NTrack& track, const NSoundTags& tags, const QString& cue);
    [[nodiscard]] static QByteArray MakeBox(const QByteArray& kind, const QByteArray& content);
};

}
