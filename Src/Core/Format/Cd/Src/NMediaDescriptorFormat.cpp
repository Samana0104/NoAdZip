#include "NMediaDescriptorFormat.h"

#include <QFileInfo>

#include "NByteParser.h"
#include "NCdSector.h"
#include "NDiscTracks.h"
#include "NIsoParser.h"
#include "NTrackFiles.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 MAX_LIST_SIZE = 16ULL * 1024 * 1024;
constexpr quint8 VERSION = 1; // the next one is encrypted

[[nodiscard]] bool IsList(const NFileReader& file)
{
    const QByteArray start = file.Peek(0, 17);
    const bool isList = start.startsWith("MEDIA DESCRIPTOR") && start.endsWith(static_cast<char>(VERSION));
    return isList;
}

// The path of the list if this is the image that belongs to it
[[nodiscard]] QString FindList(const NFileReader& file)
{
    const bool isImage = QFileInfo(file.GetPath()).suffix().compare(QLatin1StringView("mdf"), Qt::CaseInsensitive) == 0;
    const QString path = isImage ? NTrackFiles::FindTwin(file, { QStringLiteral("mds") }) : QString();
    const bool hasList = !path.isEmpty() && IsList(NFileReader(path));
    return hasList ? path : QString();
}

// Returns nothing for a DVD.
[[nodiscard]] std::vector<NDiscTrack> ParseList(const QByteArray& data, const NExtent& image)
{
    constexpr quint64 MEDIUM_OFFSET = 18;
    constexpr quint64 SESSIONS_OFFSET = 80;
    constexpr quint64 SESSION_SIZE = 24;
    constexpr quint64 TRACK_SIZE = 80;
    constexpr quint64 EXTRA_OFFSET = 12;
    constexpr quint64 START_OFFSET = 36;
    constexpr quint16 FIRST_DVD = 0x10;
    constexpr quint8 LAST_TRACK = 99;
    constexpr quint8 MODE_MASK = 0x07;
    constexpr quint8 AUDIO = 1;
    constexpr quint8 MIN_MODE = 0x80;
    NByteParser parser(data);
    parser.Seek(MEDIUM_OFFSET);
    std::vector<NDiscTrack> tracks;
    if(parser.ReadLe16() >= FIRST_DVD)
    {
        return tracks;
    }
    const quint16 sessionCount = parser.ReadLe16();
    parser.Seek(SESSIONS_OFFSET);
    const quint64 sessions = parser.ReadLe32();
    const quint64 imageEnd = image.offset + image.size;
    for(quint16 session = 0; session < sessionCount; session++)
    {
        constexpr quint64 COUNT_OFFSET = 10;
        constexpr quint64 REST_SIZE = 9;
        parser.Seek(sessions + session * SESSION_SIZE + COUNT_OFFSET);
        const quint8 itemCount = parser.ReadU8();
        parser.Skip(REST_SIZE);
        const quint64 items = parser.ReadLe32();
        for(quint8 index = 0; index < itemCount; index++)
        {
            parser.Seek(items + index * TRACK_SIZE);
            const quint8 mode = parser.ReadU8();
            parser.Skip(3);
            const quint8 number = parser.ReadU8();
            if(number == 0 || number > LAST_TRACK || mode < MIN_MODE)
            {
                continue;
            }
            parser.Seek(items + index * TRACK_SIZE + EXTRA_OFFSET);
            const quint64 extra = parser.ReadLe32();
            NDiscTrack track;
            track.number = number;
            track.isAudio = (mode & MODE_MASK) == AUDIO;
            track.step = parser.ReadLe16(); // some images keep the subcode behind each sector
            track.sectorSize = std::min(track.step, static_cast<quint32>(NCdSector::SIZE));
            parser.Seek(items + index * TRACK_SIZE + START_OFFSET);
            track.start = parser.ReadLe32();
            const quint64 offset = parser.ReadLe64();
            parser.Seek(extra + sizeof(quint32)); // behind the pause
            const quint64 count = parser.ReadLe32();
            if(offset > image.size || track.step == 0)
            {
                ThrowDamaged();
            }
            track.offset = image.offset + offset;
            NDiscTracks::SetEnd(track, track.offset + std::min(count, (imageEnd - track.offset) / track.step) * track.step);
            tracks.push_back(track);
        }
    }
    if(tracks.empty())
    {
        ThrowDamaged();
    }
    return tracks;
}

}

QStringList NMediaDescriptorFormat::GetSuffixes() const
{
    return { QStringLiteral("mds"), QStringLiteral("mdf") };
}

bool NMediaDescriptorFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = IsList(file) || !FindList(file).isEmpty();
    return isMatch;
}

NArchiveReaderPtr NMediaDescriptorFormat::Open(const NFileReaderPtr& file) const
{
    QByteArray list;
    NExtent image{ 0, file->GetSize() };
    if(IsList(*file))
    {
        list = file->ReadBlock(0, std::min(file->GetSize(), MAX_LIST_SIZE));
        NTrackFiles files(file);
        image = files.Add(QFileInfo(file->GetPath()).completeBaseName() + QStringLiteral(".mdf"));
    }
    else
    {
        const NFileReader other(FindList(*file));
        list = other.ReadBlock(0, std::min(other.GetSize(), MAX_LIST_SIZE));
    }
    std::vector<NDiscTrack> tracks = ParseList(list, image);
    NArchiveReaderPtr reader;
    if(tracks.empty())
    {
        const NFileReaderPtr view = std::make_shared<NFileReader>(file, std::vector<NExtent>{ image });
        reader = NIsoParser(view).Parse();
    }
    else
    {
        reader = NDiscTracks::Open(file, std::move(tracks));
    }
    return reader;
}

}
