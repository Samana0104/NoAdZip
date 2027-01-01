#pragma once

#include "NArchiveWriter.h"
#include "NAudioFormat.h"

namespace NoAdZip
{

// The sound that goes into a new file, and everything that belongs to it: pictures, words, texts, and tracks.
// The sound can be in any format that this app can unpack. Several files become one long sound with tracks.
class NSoundInput final
{
public:
    // Opens the files. May throw NArchiveError. The input has to live as long as this.
    NSoundInput(const NPackJob& job, const NPackInput& input);

    // The places of all formats for sound
    [[nodiscard]] static QList<NPackSlot> GetSlots();
    // Names of files with sound that can be unpacked
    [[nodiscard]] static QStringList GetPatterns();
    // Opens one file. Throws UNSUPPORTED if it has no sound that can be unpacked.
    [[nodiscard]] static NAudioContent OpenFile(const NPackItem& item);
    // Unpacks everything, for sound that does not say how long it is
    [[nodiscard]] static quint64 CountSamples(const NSound& sound);
    // The title in a name like "03 Title.wav"
    [[nodiscard]] static QString GetTitle(const QString& path);

    // Throws UNSUPPORTED for the single bits of an SACD, which need another kind of file.
    void NeedSamples() const;
    // Throws UNSUPPORTED for anything else.
    void NeedDsd() const;
    [[nodiscard]] const NSoundFormat& GetFormat() const;
    [[nodiscard]] quint64 GetCount() const; // of samples in each channel
    [[nodiscard]] quint64 GetSize() const;  // of all samples in bytes
    // The samples as WAV files store them. Reports to the monitor.
    [[nodiscard]] NSourcePtr Open() const;
    // True for the single bits of an SACD
    [[nodiscard]] bool HasDsd() const;
    // The same for a sound that NeedDsd has allowed
    [[nodiscard]] const NDsdSound& GetDsd() const;

    [[nodiscard]] const NSoundTags& GetTags() const;
    // Empty if the sound is only one piece
    [[nodiscard]] const std::vector<NSoundTrack>& GetTracks() const;
    // The list of tracks, or an empty text. name: of the file that has the sound
    [[nodiscard]] QString MakeCue(const QString& name) const;
    // Writes this list next to the new file. Formats that can store it themselves do not need this.
    void WriteCue(NFileWriter& out) const;

private:
    struct NPart
    {
        NPackItem item;
        NAudioContent content;
        quint64 count = 0;
    };

    void AddParts(const NPackJob& job);
    void ReadTags(const NPackJob& job);
    void ReadTracks(const NPackJob& job);
    [[nodiscard]] quint32 GetRate() const; // of what the tracks count

    const NPackInput& input;
    std::vector<NPart> parts;
    std::optional<NDsdSound> dsd;
    quint64 count = 0;
    NSoundTags tags;
    std::vector<NSoundTrack> tracks;
};

}
