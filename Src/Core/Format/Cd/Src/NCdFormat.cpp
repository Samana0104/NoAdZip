#include "NCdFormat.h"

#include <QFileInfo>
#include <QRegularExpression>

#include "NAlbumFiles.h"
#include "NArchiveError.h"
#include "NCdSector.h"
#include "NCueSheet.h"
#include "NDiscTracks.h"
#include "NGamePack.h"
#include "NNameDecoder.h"
#include "NNestedReader.h"
#include "NTrackFiles.h"
#include "NWaveFormat.h"

namespace NoAdZip
{

namespace
{

constexpr qsizetype MAX_LIST_SIZE = 64 * 1024;
constexpr quint64 SECTORS_IN_SECOND = 75;

[[nodiscard]] QString ReadText(const NFileReader& file)
{
    const QString text = file.GetSize() > MAX_LIST_SIZE ? QString() : NNameDecoder::Decode(file.Peek(0, static_cast<size_t>(MAX_LIST_SIZE)));
    return text;
}

[[nodiscard]] bool IsCue(const QString& text)
{
    static const QRegularExpression FILE_LINE(QStringLiteral("^\\s*FILE\\s+.+\\s+\\w+\\s*$"), QRegularExpression::MultilineOption | QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression TRACK_LINE(QStringLiteral("^\\s*TRACK\\s+\\d+\\s+[\\w/]+\\s*$"), QRegularExpression::MultilineOption | QRegularExpression::CaseInsensitiveOption);
    return !text.contains(QChar(u'\0')) && text.contains(FILE_LINE) && text.contains(TRACK_LINE);
}

// Number, start on the disc, kind, size of a sector, file, and position in the file
[[nodiscard]] QRegularExpression GetGdiLine()
{
    return QRegularExpression(QStringLiteral("^[ \\t]*(\\d+)[ \\t]+(\\d+)[ \\t]+([04])[ \\t]+(\\d+)[ \\t]+(?:\"([^\"\\r\\n]+)\"|(\\S+))[ \\t]+(\\d+)\\s*$"), QRegularExpression::MultilineOption);
}

[[nodiscard]] bool IsGdi(const QString& text)
{
    static const QRegularExpression START(QStringLiteral("^\\s*\\d+\\s*[\\r\\n]"));
    return !text.contains(QChar(u'\0')) && text.contains(START) && text.contains(GetGdiLine());
}

class NCueParser final
{
public:
    // skipped: the files with these numbers belong to somebody else
    NCueParser(const NFileReaderPtr& file, NTrackFiles& files, std::vector<bool> skipped = {})
        : file(file)
        , files(&files)
        , skipped(std::move(skipped))
    {
    }

    [[nodiscard]] std::vector<NDiscTrack> Parse(const QString& text)
    {
        static const QRegularExpression FILE_LINE(QStringLiteral("^FILE\\s+(?:\"([^\"]+)\"|(.+?))\\s+(\\w+)$"), QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression TRACK_LINE(QStringLiteral("^TRACK\\s+(\\d+)\\s+([\\w/]+)$"), QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression TITLE_LINE(QStringLiteral("^TITLE\\s+\"?(.*?)\"?$"), QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression TIME_LINE(QStringLiteral("^(INDEX\\s+(\\d+)|PREGAP|POSTGAP)\\s+(\\d+):(\\d+):(\\d+)$"), QRegularExpression::CaseInsensitiveOption);
        for(const QString& untrimmed : text.split(QLatin1Char('\n')))
        {
            const QString line = untrimmed.trimmed();
            const QRegularExpressionMatch fileMatch = FILE_LINE.match(line);
            const QRegularExpressionMatch trackMatch = TRACK_LINE.match(line);
            const QRegularExpressionMatch timeMatch = TIME_LINE.match(line);
            const QRegularExpressionMatch titleMatch = TITLE_LINE.match(line);
            if(fileMatch.hasMatch())
            {
                OpenFile(fileMatch.captured(1) + fileMatch.captured(2), fileMatch.captured(3).toUpper());
            }
            else if(trackMatch.hasMatch())
            {
                AddTrack(trackMatch.captured(1).toInt(), trackMatch.captured(2).toUpper());
            }
            else if(timeMatch.hasMatch() && this->isInTrack)
            {
                const quint64 seconds = timeMatch.captured(3).toULongLong() * 60 + timeMatch.captured(4).toULongLong();
                AddTime(timeMatch.captured(1).at(0).toUpper(), timeMatch.captured(2), seconds * SECTORS_IN_SECOND + timeMatch.captured(5).toULongLong());
            }
            else if(titleMatch.hasMatch() && this->isInTrack)
            {
                (this->hasIndex ? this->current : this->next).title = titleMatch.captured(1);
            }
            else if(line.startsWith(QStringLiteral("REM HIGH-DENSITY AREA"), Qt::CaseInsensitive))
            {
                // The files of a Dreamcast disc
                CloseTrack();
                this->fileStart = NDiscTracks::HIGH_DENSITY_START;
                this->isStartFixed = true;
            }
        }
        CloseTrack();
        return std::move(this->tracks);
    }

private:
    void OpenFile(const QString& name, const QString& kind)
    {
        CloseTrack();
        this->hasFile = this->fileIndex >= this->skipped.size() || !this->skipped[this->fileIndex];
        this->fileIndex++;
        if(!this->hasFile)
        {
            return;
        }
        if(!this->isStartFixed)
        {
            this->fileStart = this->discEnd;
        }
        this->isStartFixed = false;
        this->fileData = this->files->Add(name);
        this->isBigEndian = kind == QLatin1StringView("MOTOROLA");
        if(kind == QLatin1StringView("WAVE"))
        {
            SkipWavHeader();
        }
        else if(kind != QLatin1StringView("BINARY") && !this->isBigEndian)
        {
            ThrowUnsupported(QStringLiteral("CUE ") + kind);
        }
        this->position = this->fileData.offset;
        this->positionSector = 0;
    }

    void SkipWavHeader()
    {
        constexpr size_t MAX_HEADER_SIZE = 4096;
        constexpr qsizetype PART_HEADER_SIZE = 8;
        const qsizetype start = this->file->Peek(this->fileData.offset, MAX_HEADER_SIZE).indexOf("data");
        if(start < 0 || static_cast<quint64>(start + PART_HEADER_SIZE) > this->fileData.size)
        {
            ThrowDamaged();
        }
        this->fileData.offset += static_cast<quint64>(start + PART_HEADER_SIZE);
        this->fileData.size -= static_cast<quint64>(start + PART_HEADER_SIZE);
    }

    void AddTrack(int number, const QString& kind)
    {
        if(this->fileIndex == 0)
        {
            ThrowDamaged();
        }
        this->isInTrack = this->hasFile;
        this->next = {};
        this->next.number = number;
        this->next.isAudio = kind == QLatin1StringView("AUDIO");
        this->next.isBigEndian = this->isBigEndian;
        const quint32 size = kind.section(QLatin1Char('/'), 1, 1).toUInt();
        this->next.sectorSize = size == 0 ? static_cast<quint32>(NCdSector::SIZE) : size;
        this->next.step = this->next.sectorSize;
        this->hasIndex = false;
        this->silence = 0;
    }

    // kind: I for an index, P for silence that is not in the file
    void AddTime(QChar kind, const QString& index, quint64 sector)
    {
        if(kind == QLatin1Char('P'))
        {
            if(!this->hasIndex)
            {
                this->silence = sector;
            }
            return;
        }
        if(sector < this->positionSector)
        {
            ThrowDamaged();
        }
        if(!this->hasIndex)
        {
            // The track before ends here.
            const quint32 step = this->hasTrack ? this->current.step : this->next.step;
            const quint64 start = this->position + (sector - this->positionSector) * step;
            FinishCurrent(start);
            this->addedSectors += this->silence;
            this->next.offset = start;
            this->next.start = this->fileStart + this->addedSectors + sector;
            this->position = start;
            this->positionSector = sector;
            this->current = this->next;
            this->hasTrack = true;
            this->hasIndex = true;
        }
        if(index.toInt() == 1)
        {
            this->current.pauseCount = sector - this->positionSector;
        }
    }

    void FinishCurrent(quint64 end)
    {
        if(this->hasTrack)
        {
            NDiscTracks::SetEnd(this->current, std::min(end, this->fileData.offset + this->fileData.size));
            this->discEnd = this->current.start + this->current.count;
            this->tracks.push_back(this->current);
            this->hasTrack = false;
        }
    }

    void CloseTrack()
    {
        FinishCurrent(this->fileData.offset + this->fileData.size);
        this->isInTrack = false;
        this->addedSectors = 0;
    }

    NFileReaderPtr file;
    NTrackFiles* files;
    std::vector<bool> skipped;
    size_t fileIndex = 0; // of the next one
    std::vector<NDiscTrack> tracks;
    NDiscTrack next;    // seen, but not started
    NDiscTrack current; // its end is not known yet
    bool hasFile = false;
    bool hasTrack = false;
    bool isInTrack = false;
    bool hasIndex = false;
    bool isBigEndian = false;
    bool isStartFixed = false;
    NExtent fileData;
    quint64 fileStart = 0;      // sector on the disc
    quint64 discEnd = 0;        // sector
    quint64 position = 0;       // of the current track in the file
    quint64 positionSector = 0; // the same as a sector of this file
    quint64 silence = 0;
    quint64 addedSectors = 0; // silence since the start of the file
};

[[nodiscard]] std::vector<NDiscTrack> ParseGdi(const QString& text, NTrackFiles& files)
{
    std::vector<NDiscTrack> tracks;
    QRegularExpressionMatchIterator lines = GetGdiLine().globalMatch(text);
    while(lines.hasNext())
    {
        const QRegularExpressionMatch line = lines.next();
        const NExtent data = files.Add(line.captured(5) + line.captured(6));
        NDiscTrack track;
        track.number = line.captured(1).toInt();
        track.start = line.captured(2).toULongLong();
        track.isAudio = line.captured(3) == QLatin1StringView("0");
        track.sectorSize = line.captured(4).toUInt();
        track.step = track.sectorSize;
        track.offset = data.offset + line.captured(7).toULongLong();
        NDiscTracks::SetEnd(track, data.offset + data.size);
        tracks.push_back(track);
    }
    return tracks;
}

// A list of tracks next to the image, which has more than the image alone
[[nodiscard]] QString FindCue(const NFileReader& file)
{
    const QFileInfo image(file.GetPath());
    const QString text = NCueSheet::FindNeighbor(file.GetPath());
    const bool isRight = text.contains(QLatin1Char('"') + image.fileName() + QLatin1Char('"'), Qt::CaseInsensitive) && IsCue(text);
    return isRight ? text : QString();
}

// Which files of the list are sound of its own kind, and not sectors of a CD
[[nodiscard]] std::vector<bool> FindSounds(const NCueSheet& sheet, const NFileReader& file)
{
    constexpr quint32 CD_RATE = 44100;
    const bool isAlbum = std::ranges::all_of(sheet.tracks, [](const NCueSheet::NTrack& track)
                                             {
                                                 return track.kind == QLatin1StringView("AUDIO");
                                             });
    std::vector<bool> isSound;
    for(const NCueSheet::NFile& item : sheet.files)
    {
        const bool isImage = item.kind == QLatin1StringView("BINARY") || item.kind == QLatin1StringView("MOTOROLA");
        bool isPlain = false;
        const QString path = NGamePack::GetNeighbor(file, item.name);
        if(!isImage && !isAlbum && QFileInfo::exists(path))
        {
            const NFileReader wave(path);
            if(NWaveFormat().IsMatch(wave))
            {
                const NWaveFormat::NHead head = NWaveFormat::ReadHead(wave);
                isPlain = head.isWav && head.layout.IsUsual() && head.format.rate == CD_RATE && head.format.GetFrameSize() == NSoundFormat{}.GetFrameSize() && head.format.channels == NSoundFormat{}.channels;
            }
        }
        isSound.push_back(!isImage && !isPlain);
    }
    return isSound;
}

[[nodiscard]] NArchiveReaderPtr OpenCue(const NFileReaderPtr& file, const QString& text, NTrackFiles& files)
{
    const NCueSheet sheet = NCueSheet::Parse(text);
    const std::vector<bool> isSound = FindSounds(sheet, *file);
    const bool hasSound = std::ranges::find(isSound, true) != isSound.end();
    const bool hasSectors = std::ranges::find(isSound, false) != isSound.end();
    NArchiveReaderPtr sectors;
    if(hasSectors)
    {
        sectors = NDiscTracks::Open(file, NCueParser(file, files, isSound).Parse(text));
    }
    if(!hasSound)
    {
        return sectors;
    }
    NArchiveReaderPtr sound = NAlbumFiles::Open(file, sheet, isSound, files);
    if(!hasSectors)
    {
        return sound;
    }
    const auto keep = [](const QString& path)
    {
        return path;
    };
    auto joined = std::make_unique<NNestedReader>();
    joined->Add(std::move(sectors), keep);
    joined->Add(std::move(sound), keep);
    return joined;
}

}

QStringList NCdFormat::GetSuffixes() const
{
    return { QStringLiteral("cue"), QStringLiteral("gdi"), QStringLiteral("bin"), QStringLiteral("img") };
}

bool NCdFormat::IsMatch(const NFileReader& file) const
{
    const QString text = ReadText(file);
    const bool isMatch = NDiscTracks::IsRaw(file) || IsCue(text) || IsGdi(text);
    return isMatch;
}

NArchiveReaderPtr NCdFormat::Open(const NFileReaderPtr& file) const
{
    NTrackFiles files(file);
    NArchiveReaderPtr reader;
    const bool isImage = NDiscTracks::IsRaw(*file);
    const QString text = isImage ? FindCue(*file) : ReadText(*file);
    if(isImage && !text.isEmpty())
    {
        files.AddSelf();
    }
    if(!isImage && !IsCue(text))
    {
        reader = NDiscTracks::Open(file, ParseGdi(text, files));
    }
    else if(!text.isEmpty())
    {
        reader = OpenCue(file, text, files);
    }
    else
    {
        NDiscTrack track;
        track.number = 1;
        track.sectorSize = static_cast<quint32>(NCdSector::SIZE);
        track.step = track.sectorSize;
        NDiscTracks::SetEnd(track, file->GetSize());
        reader = NDiscTracks::Open(file, { track });
    }
    return reader;
}

}
