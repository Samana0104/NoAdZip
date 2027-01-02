#pragma once

#include "NPackedReader.h"
#include "NSampleSource.h"

namespace NoAdZip
{

struct NCueSheet;

// Sound that can be unpacked
struct NSound
{
    NSoundFormat format;
    std::optional<quint64> count;     // of samples in each channel
    std::function<NSourcePtr()> open; // returns the samples as WAV files store them
    quint64 memory = 0;               // what the decoder needs, if it is a lot
    // The start and the end of the WAV file that was packed, so that it comes back without a change. They can be empty.
    QByteArray head;
    QByteArray tail;
    bool hasRest = false; // The stream goes on with the end of the WAV file behind the samples.
};

// A piece of a long sound, such as a song of an album
struct NSoundTrack
{
    int number = 0;
    QString title;
    quint64 start = 0; // sample
};

// Shows sound as WAV files.
class NSoundFiles final
{
public:
    NSoundFiles() = delete;

    // size: of the samples in bytes. isOld: only uses what the oldest programs know
    [[nodiscard]] static QByteArray MakeWavHead(const NSoundFormat& format, quint64 size, bool isOld = false);
    // Unpacks a whole sound that says how long it is
    [[nodiscard]] static QByteArray MakeWav(const NSound& sound);
    // The name of a track, without the suffix
    [[nodiscard]] static QString GetTrackName(int number, const QString& title);
    // Adds one file, or one for each track. name: of the whole sound, without the suffix
    static void Add(NPackedReader& reader, const QString& name, const NSound& sound, const std::vector<NSoundTrack>& tracks = {});
    // Sound in blocks that can be unpacked without the ones before them, which several threads do. unpack: appends the samples of
    // the block with this number. counts: how many samples each block has for each channel
    using NUnpack = std::function<void(size_t index, NSampleSource::NSamples& out)>;
    [[nodiscard]] static NSourcePtr OpenBlocks(const NSoundFormat& format, std::vector<quint32> counts, NUnpack unpack);
    // The tracks of a list that lie in one file
    [[nodiscard]] static std::vector<NSoundTrack> GetTracks(const NCueSheet& sheet, size_t file, quint32 rate);
};

}
