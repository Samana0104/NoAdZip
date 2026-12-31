#include "NCloneCdFormat.h"

#include <QFileInfo>
#include <QRegularExpression>

#include "NCdSector.h"
#include "NCdText.h"
#include "NDiscTracks.h"
#include "NTrackFiles.h"

namespace NoAdZip
{

namespace
{

constexpr size_t MAX_LIST_SIZE = 1024 * 1024;

[[nodiscard]] QString ReadList(const NFileReader& file)
{
    const QByteArray start = file.Peek(0, 64);
    const QString text = start.trimmed().startsWith("[CloneCD]") ? QString::fromLatin1(file.Peek(0, MAX_LIST_SIZE)) : QString();
    return text;
}

// The path of the list if this is the image that belongs to it
[[nodiscard]] QString FindList(const NFileReader& file)
{
    const bool isImage = QFileInfo(file.GetPath()).suffix().compare(QLatin1StringView("img"), Qt::CaseInsensitive) == 0;
    const QString path = isImage ? NTrackFiles::FindTwin(file, { QStringLiteral("ccd") }) : QString();
    const bool isList = !path.isEmpty() && !ReadList(NFileReader(path)).isEmpty();
    return isList ? path : QString();
}

// What the table of contents of the disc says
struct NTocItem
{
    int session = 0;
    int point = 0; // the number of a track, or a mark
    bool isAudio = false;
    qint64 sector = 0;
};

class NListParser final
{
public:
    [[nodiscard]] std::vector<NDiscTrack> Parse(const QString& text, const NExtent& image)
    {
        static const QRegularExpression PART(QStringLiteral("^\\[(\\w+)(?:\\s+(\\d+))?\\]$"));
        for(const QString& untrimmed : text.split(QLatin1Char('\n')))
        {
            const QString line = untrimmed.trimmed();
            const QRegularExpressionMatch part = PART.match(line);
            if(part.hasMatch())
            {
                StartPart(part.captured(1).toLower());
            }
            else if(line.contains(QLatin1Char('=')))
            {
                ReadValue(line.section(QLatin1Char('='), 0, 0).trimmed().toLower(), line.section(QLatin1Char('='), 1).trimmed());
            }
        }
        const std::vector<NDiscTrack> tracks = MakeTracks(image);
        return tracks;
    }

private:
    void StartPart(const QString& name)
    {
        constexpr size_t MAX_ITEMS = 1000;
        this->part = name;
        if(name == QLatin1StringView("entry") && this->items.size() < MAX_ITEMS)
        {
            this->items.push_back({});
        }
    }

    void ReadValue(const QString& name, const QString& value)
    {
        constexpr int DATA_FLAG = 4;
        if(this->part == QLatin1StringView("cdtext") && name.startsWith(QLatin1StringView("entry ")))
        {
            constexpr qsizetype SHORT_PACK_SIZE = 16;
            this->texts += QByteArray::fromHex(value.toLatin1()).leftJustified(SHORT_PACK_SIZE, '\0', true);
        }
        else if(this->part == QLatin1StringView("entry") && !this->items.empty())
        {
            NTocItem& item = this->items.back();
            const qint64 number = value.toLongLong(nullptr, 0);
            if(name == QLatin1StringView("session"))
            {
                item.session = static_cast<int>(number);
            }
            else if(name == QLatin1StringView("point"))
            {
                item.point = static_cast<int>(number);
            }
            else if(name == QLatin1StringView("control"))
            {
                item.isAudio = (number & DATA_FLAG) == 0;
            }
            else if(name == QLatin1StringView("plba"))
            {
                item.sector = number;
            }
        }
    }

    [[nodiscard]] std::vector<NDiscTrack> MakeTracks(const NExtent& image) const
    {
        constexpr int END = 0xA2;
        constexpr int LAST_TRACK = 99;
        constexpr qsizetype SHORT_PACK_SIZE = 16;
        const QMap<int, QString> titles = NCdText::ReadTitles(this->texts, SHORT_PACK_SIZE);
        std::vector<NDiscTrack> tracks;
        qint64 missing = 0; // the image has no sectors between two sessions
        qint64 lastEnd = 0;
        int session = 0;
        for(const NTocItem& item : this->items)
        {
            session = std::max(session, item.session);
        }
        for(int number = 1; number <= session; number++)
        {
            std::vector<NTocItem> found;
            qint64 end = std::numeric_limits<qint64>::max();
            for(const NTocItem& item : this->items)
            {
                if(item.session == number && item.point >= 1 && item.point <= LAST_TRACK)
                {
                    found.push_back(item);
                }
                end = item.session == number && item.point == END ? item.sector : end;
            }
            std::ranges::sort(found, {}, &NTocItem::sector);
            missing += !tracks.empty() && !found.empty() ? found.front().sector - lastEnd : 0;
            for(size_t index = 0; index < found.size(); index++)
            {
                const qint64 next = index + 1 < found.size() ? found[index + 1].sector : end;
                const qint64 place = found[index].sector - missing;
                if(found[index].sector < 0 || place < 0 || next < found[index].sector || place > std::numeric_limits<qint32>::max())
                {
                    ThrowDamaged();
                }
                NDiscTrack track;
                track.number = found[index].point;
                track.title = titles.value(track.number);
                track.isAudio = found[index].isAudio;
                track.start = static_cast<quint64>(found[index].sector);
                track.sectorSize = static_cast<quint32>(NCdSector::SIZE);
                track.step = track.sectorSize;
                const quint64 imageEnd = image.offset + image.size;
                const quint64 count = static_cast<quint64>(next - found[index].sector);
                track.offset = image.offset + static_cast<quint64>(place) * track.step;
                NDiscTracks::SetEnd(track, track.offset > imageEnd ? 0 : track.offset + std::min(count, (imageEnd - track.offset) / track.step) * track.step);
                tracks.push_back(track);
            }
            lastEnd = end;
        }
        return tracks;
    }

    QString part;
    std::vector<NTocItem> items;
    QByteArray texts;
};

}

QStringList NCloneCdFormat::GetSuffixes() const
{
    return { QStringLiteral("ccd") };
}

bool NCloneCdFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = !ReadList(file).isEmpty() || !FindList(file).isEmpty();
    return isMatch;
}

NArchiveReaderPtr NCloneCdFormat::Open(const NFileReaderPtr& file) const
{
    QString text = ReadList(*file);
    NExtent image{ 0, file->GetSize() };
    if(text.isEmpty())
    {
        text = ReadList(NFileReader(FindList(*file)));
    }
    else
    {
        NTrackFiles files(file);
        image = files.Add(QFileInfo(file->GetPath()).completeBaseName() + QStringLiteral(".img"));
    }
    NArchiveReaderPtr reader = NDiscTracks::Open(file, NListParser().Parse(text, image));
    return reader;
}

}
