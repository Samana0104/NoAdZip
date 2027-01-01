#pragma once

#include "NFileReader.h"
#include "NPackedReader.h"

namespace NoAdZip
{

// What a sound file says about itself: texts, pictures, words of the song, and where its parts start.
// Names are the ones of FLAC and Ogg files (TITLE, ARTIST, ALBUM, ...), whatever the file uses.
class NSoundTags final
{
public:
    struct NChapter
    {
        double seconds = 0;
        QString title;
    };
    struct NPicture
    {
        QByteArray data;
        quint32 kind = 0; // the number for its use in ID3 and FLAC
    };

    static constexpr quint64 MAX_SIZE = 256ULL * 1024 * 1024; // of all tags in one file

    // Ignores empty values. Some names are not only texts, such as LYRICS and CUESHEET.
    void Add(const QString& name, const QString& value);
    // The same, but older values with this name are gone.
    void Set(const QString& name, const QString& value);
    void AddPicture(const QByteArray& data, quint32 kind);
    void AddChapter(double seconds, const QString& title);

    // Tags that any file can have in front of its data. Returns the position behind them.
    [[nodiscard]] quint64 ReadStart(const NFileReader& file);
    // Tags that any file can have behind its data. Returns the position in front of them.
    [[nodiscard]] quint64 ReadEnd(const NFileReader& file);
    // An ID3 tag with its header. Damaged parts are left out.
    void ReadId3(const QByteArray& data);
    // The list of FLAC and Ogg files. Throws DAMAGED.
    void ReadVorbis(const QByteArray& data);
    // The block of FLAC files. Throws DAMAGED.
    void ReadFlacPicture(const QByteArray& data);

    [[nodiscard]] QString Get(const QString& name) const;
    [[nodiscard]] const QString& GetCue() const;
    [[nodiscard]] const std::vector<NChapter>& GetChapters() const;

    // Adds what was found as files. name: of the sound, without the suffix
    void AddFiles(NPackedReader& reader, const NFileReaderPtr& file, const QString& name) const;

    // Names and values, without the ones that have a place of their own
    [[nodiscard]] const QList<std::pair<QString, QString>>& GetTexts() const;
    [[nodiscard]] const std::vector<NPicture>& GetPictures() const;
    [[nodiscard]] const QString& GetLyrics() const;
    void ClearPictures();

    // Such as 01:23:45.678
    [[nodiscard]] static QString FormatTime(double seconds);
    // What a picture is called when it is a file, and the other way round: 0 if the name says nothing
    [[nodiscard]] static QString GetPictureName(quint32 kind);
    [[nodiscard]] static quint32 GetPictureKind(const QString& name);

private:
    void ReadId3Frame(const QByteArray& id, const QByteArray& data);
    void ReadId3Lyrics(const QByteArray& data);
    // A tag with the layout of Monkey's Audio, without its footer
    void ReadApe(const QByteArray& data);
    void ReadOldId3(const QByteArray& data);

    QList<std::pair<QString, QString>> texts;
    std::vector<NPicture> pictures;
    std::vector<NChapter> chapters;
    QString cue;
    QString lyrics;
};

}
