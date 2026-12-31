#include "NAlbumFiles.h"

#include <QFileInfo>

#include "NGamePack.h"

namespace NoAdZip
{

namespace
{

[[nodiscard]] std::vector<NSoundTrack> GetTracks(const NCueSheet& sheet, size_t file, const NAudioContent& content)
{
    // The sound of an SACD counts bytes instead of samples.
    const quint32 rate = content.dsd ? content.dsd->rate / 8 : content.sound ? content.sound->format.rate
                                                                             : 0;
    const std::vector<NSoundTrack> tracks = NSoundFiles::GetTracks(sheet, file, rate);
    return tracks;
}

// The file that the list means. It can have another suffix, because it was packed after the list was made.
[[nodiscard]] QString FindFile(const NFileReader& list, const NCueSheet& sheet, size_t index)
{
    static const QStringList SUFFIXES{ QStringLiteral("flac"), QStringLiteral("ape"), QStringLiteral("wv"), QStringLiteral("tta"), QStringLiteral("m4a"), QStringLiteral("aiff"), QStringLiteral("aif"), QStringLiteral("shn"), QStringLiteral("w64"), QStringLiteral("caf"), QStringLiteral("ogg"), QStringLiteral("oga"), QStringLiteral("dsf"), QStringLiteral("dff"), QStringLiteral("wav") };
    const QFileInfo named(NGamePack::GetNeighbor(list, sheet.files[index].name));
    QString found = named.exists() ? named.fileName() : QString();
    for(const QString& suffix : SUFFIXES)
    {
        const QString candidate = named.completeBaseName() + QLatin1Char('.') + suffix;
        if(found.isEmpty() && QFileInfo::exists(NGamePack::GetNeighbor(list, candidate)))
        {
            found = candidate;
        }
    }
    if(found.isEmpty() && sheet.files.size() == 1)
    {
        // Both files were renamed.
        found = QFileInfo(NTrackFiles::FindTwin(list, SUFFIXES)).fileName();
    }
    return found.isEmpty() ? named.fileName() : found;
}

}

std::vector<NSoundTrack> NAlbumFiles::FindTracks(const NCueSheet& sheet, const QString& path, const NAudioContent& content)
{
    const QString name = QFileInfo(path).completeBaseName();
    size_t index = 0;
    // A list inside of the file may use any name.
    for(size_t candidate = 0; candidate < sheet.files.size() && sheet.files.size() > 1; candidate++)
    {
        const bool isSame = QFileInfo(NGamePack::CleanPath(sheet.files[candidate].name)).completeBaseName().compare(name, Qt::CaseInsensitive) == 0;
        index = isSame ? candidate : index;
    }
    const std::vector<NSoundTrack> tracks = GetTracks(sheet, index, content);
    return tracks;
}

NArchiveReaderPtr NAlbumFiles::Open(const NFileReaderPtr& file, const NCueSheet& sheet, const std::vector<bool>& isUsed, NTrackFiles& files)
{
    auto reader = std::make_unique<NPackedReader>();
    const qsizetype usedCount = std::ranges::count(isUsed, true);
    NSoundTags tags;
    for(size_t index = 0; index < sheet.files.size(); index++)
    {
        if(!isUsed[index])
        {
            continue;
        }
        const QString name = FindFile(*file, sheet, index);
        const NFileReaderPtr part = std::make_shared<NFileReader>(file, std::vector<NExtent>{ files.Add(name) });
        const std::optional<NAudioContent> content = NAudioFormat::Find(part);
        if(!content || (!content->sound && !content->dsd))
        {
            ThrowUnsupported(content ? content->codec : QStringLiteral("CUE ") + sheet.files[index].kind);
        }
        const std::vector<NSoundTrack> tracks = GetTracks(sheet, index, *content);
        const QString wholeName = tracks.size() == 1 ? NSoundFiles::GetTrackName(tracks.front().number, tracks.front().title) : QFileInfo(name).completeBaseName();
        if(content->sound)
        {
            NSoundFiles::Add(*reader, wholeName, *content->sound, tracks);
        }
        if(content->dsd)
        {
            NDsdFile::Add(*reader, wholeName, *content->dsd, tracks);
        }
        if(usedCount == 1)
        {
            tags = content->tags;
        }
    }
    tags.Add(QStringLiteral("ALBUM"), sheet.title);
    tags.Add(QStringLiteral("ALBUMARTIST"), sheet.artist);
    tags.AddFiles(*reader, file, QFileInfo(file->GetPath()).completeBaseName());
    return reader;
}

}
