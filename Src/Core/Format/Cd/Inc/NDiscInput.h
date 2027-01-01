#pragma once

#include "NArchiveWriter.h"
#include "NPackLayout.h"
#include "NSoundInput.h"

namespace NoAdZip
{

// The tracks of a new CD: one with files if there are any, and then one for each song. All sectors are whole.
class NDiscInput final
{
public:
    struct NTrack
    {
        int number = 0;
        quint8 mode = 0;   // of the data, or 0 for sound
        quint64 pause = 0; // empty sectors in front of the start
        quint64 start = 0; // sector on the disc
        quint64 count = 0; // of sectors, without the pause
        QString title;
        QString artist;

        [[nodiscard]] bool IsAudio() const
        {
            return this->mode == 0;
        }
    };

    // A line in the table of contents of the disc
    struct NPoint
    {
        quint8 point = 0; // the number of a track, or a mark for the first, the last, and the end
        bool isAudio = false;
        std::array<quint8, 3> time{};
    };

    static constexpr quint64 PAUSE = 150; // two seconds

    // Opens the files. May throw NArchiveError. The input has to live as long as this.
    // isDreamcast: a small first part, and a second one with the files that starts at HIGH_DENSITY_START
    NDiscInput(const NPackJob& job, const NPackInput& input, bool isDreamcast = false);

    [[nodiscard]] static QList<NPackSlot> GetSlots(bool isDreamcast = false);
    [[nodiscard]] const std::vector<NTrack>& GetTracks() const;
    [[nodiscard]] quint64 GetEnd() const; // the sector behind the last track
    [[nodiscard]] QString GetTitle() const;
    [[nodiscard]] QString GetArtist() const;
    [[nodiscard]] bool HasTexts() const;
    // The kind of the disc in its table of contents: 0, or 0x20 if a track has mode 2
    [[nodiscard]] quint8 GetKind() const;

    [[nodiscard]] std::vector<NPoint> GetContents() const;
    // The texts as they are stored on the disc
    [[nodiscard]] QByteArray MakeTexts() const;
    // The sectors before the first track, which only some images have
    [[nodiscard]] std::vector<quint8> MakeFirstPause() const;

    // The whole disc with the pauses between the tracks. Reports to the monitor. This has to live as long as the source.
    // isBigEndian: the samples of the sound
    [[nodiscard]] NSourcePtr Open(bool isBigEndian = false) const;
    // One track without the pause
    [[nodiscard]] NSourcePtr OpenTrack(size_t index, bool isBigEndian = false) const;
    static void Copy(NByteSource& source, NByteSink& sink);

private:
    // Minutes, seconds, and frames since the start of the disc
    [[nodiscard]] static std::array<quint8, 3> GetTime(quint64 sector);

    class NSource;

    struct NSong
    {
        NPackItem item;
        NAudioContent content;
        quint64 count = 0; // of sectors
    };

    // Where the sectors of a track come from: a layout, a song, or neither for silence
    struct NOrigin
    {
        std::optional<size_t> layout;
        bool isWhole = false; // the layout has whole sectors
        std::optional<size_t> song;
        quint64 songStart = 0; // sector in the song
    };

    void AddFiles(const QList<NPackItem>& items, const QByteArray& system, quint64 start);
    void AddImage(const NPackItem& item);
    void AddData(NPackLayout layout, quint64 start, bool isWhole, quint8 mode);
    void AddSong(const NPackItem& item);
    void AddDreamcast(const NPackJob& job, const QByteArray& system);
    void AddTrack(NTrack track, const NOrigin& origin);

    const NPackInput& input;
    quint64 maxEnd;
    std::vector<NTrack> tracks;
    std::vector<NOrigin> origins; // for each track
    std::vector<NPackLayout> layouts;
    std::vector<NSong> songs;
    QString title;
    QString artist;
};

}
