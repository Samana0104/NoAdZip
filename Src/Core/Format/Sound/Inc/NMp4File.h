#pragma once

#include "NFileReader.h"

namespace NoAdZip
{

// The boxes of an MP4 or QuickTime file, and the tables that say where the data of each track is
class NMp4File final
{
public:
    struct NTrack
    {
        quint32 number = 0;
        QByteArray kind;  // "soun", "vide", "text", ...
        QByteArray codec; // "mp4a", "alac", ...
        QByteArray setup; // what the codec needs to start, with the head of its box
        quint32 rate = 0; // for sound
        quint16 channels = 0;
        quint32 timeScale = 1;                          // units in a second
        std::vector<quint32> chapters;                  // numbers of the tracks that name parts of this one
        std::vector<NExtent> samples;                   // packets
        std::vector<std::pair<quint32, quint32>> times; // how many samples take how long
        quint64 skip = 0;                               // units at the start that are not played
        std::optional<quint64> length;                  // units that are played
    };

    // Reads only the table of contents. Throws DAMAGED, or UNSUPPORTED for files that are made for streaming.
    explicit NMp4File(const NFileReader& file);

    // Size, kind, and the start of the data for each box in a list
    struct NBox
    {
        QByteArray kind;
        QByteArray data;
    };
    [[nodiscard]] static std::vector<NBox> ReadBoxes(const QByteArray& data);
    [[nodiscard]] static QByteArray Find(const std::vector<NBox>& boxes, const QByteArray& kind);

    [[nodiscard]] const std::vector<NTrack>& GetTracks() const;
    [[nodiscard]] const QByteArray& GetUserData() const; // box "udta"

private:
    void ReadTrack(const QByteArray& data);
    void ReadEdits(const QByteArray& data, NTrack& track) const;
    static void ReadCodec(const QByteArray& data, NTrack& track);
    static void ReadSamples(const std::vector<NBox>& boxes, NTrack& track);

    std::vector<NTrack> tracks;
    QByteArray userData;
    quint32 timeScale = 1; // of the whole file
};

}
