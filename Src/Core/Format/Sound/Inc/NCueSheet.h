#pragma once

#include <QStringList>

namespace NoAdZip
{

// The list of tracks of an album (.cue). It comes with the image of a disc, or with one long piece of sound.
struct NCueSheet
{
    static constexpr quint64 SECTORS_IN_SECOND = 75; // the unit of all times

    struct NFile
    {
        QString name;
        QString kind; // in capital letters: BINARY, WAVE, ...
    };
    struct NIndex
    {
        int number = 0;  // 0 for the pause before the track, 1 for its start
        size_t file = 0; // place in files
        quint64 sector = 0;
    };
    struct NTrack
    {
        int number = 0;
        QString kind; // in capital letters: AUDIO, MODE1/2352, ...
        QString title;
        QString artist;
        std::vector<NIndex> indexes;

        // Where the track starts, or nullptr if the list does not say it
        [[nodiscard]] const NIndex* GetStart() const;
    };

    QString title;
    QString artist;
    std::vector<NFile> files;
    std::vector<NTrack> tracks;

    // Skips lines that it does not know. The result has no tracks if the text is something else.
    [[nodiscard]] static NCueSheet Parse(const QString& text);
    // The list as a text
    [[nodiscard]] QString MakeText() const;
    // Reads the list next to a file, which has the same name. Returns an empty text if there is none.
    [[nodiscard]] static QString FindNeighbor(const QString& path);
};

}
