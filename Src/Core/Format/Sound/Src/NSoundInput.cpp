#include "NSoundInput.h"

#include <QFileInfo>
#include <QRegularExpression>

#include "NArchiveError.h"
#include "NCueSheet.h"
#include "NNameDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView SOUND{ "sound" };
constexpr QLatin1StringView PICTURES{ "pictures" };
constexpr QLatin1StringView LYRICS{ "lyrics" };
constexpr QLatin1StringView TAGS{ "tags" };
constexpr QLatin1StringView TRACK_LIST{ "trackList" };
constexpr QLatin1StringView CHAPTERS{ "chapters" };
constexpr quint64 MAX_TEXT_SIZE = 16 * 1024 * 1024;

struct NTextSlot
{
    QLatin1StringView key;
    QLatin1StringView tag;
};

constexpr std::array TEXT_SLOTS{
    NTextSlot{ QLatin1StringView("title"), QLatin1StringView("TITLE") }, NTextSlot{ QLatin1StringView("artist"), QLatin1StringView("ARTIST") },
    NTextSlot{ QLatin1StringView("album"), QLatin1StringView("ALBUM") }, NTextSlot{ QLatin1StringView("albumArtist"), QLatin1StringView("ALBUMARTIST") },
    NTextSlot{ QLatin1StringView("trackNumber"), QLatin1StringView("TRACKNUMBER") }, NTextSlot{ QLatin1StringView("date"), QLatin1StringView("DATE") },
    NTextSlot{ QLatin1StringView("genre"), QLatin1StringView("GENRE") }, NTextSlot{ QLatin1StringView("comment"), QLatin1StringView("COMMENT") }
};

// Opens parts one after another. The monitor counts the bytes of the files, so this reports the same share of them.
class NJoinedSound final : public NByteSource
{
public:
    struct NPart
    {
        std::function<NSourcePtr()> open;
        quint64 size = 0;       // of what comes out
        quint64 storedSize = 0; // of the file
    };

    NJoinedSound(std::vector<NPart> parts, const NPackMonitor& monitor)
        : parts(std::move(parts))
        , monitor(monitor)
    {
    }

    [[nodiscard]] size_t Read(quint8* out, size_t size) override
    {
        size_t count = 0;
        while(count == 0 && size > 0 && this->index < this->parts.size())
        {
            const NPart& part = this->parts[this->index];
            const size_t wanted = static_cast<size_t>(std::min<quint64>(size, part.size - this->position));
            if(wanted == 0)
            {
                Report(part, part.storedSize);
                this->index++;
                this->position = 0;
                this->reported = 0;
                this->current.reset();
                continue;
            }
            if(!this->current)
            {
                this->current = part.open();
            }
            count = this->current->Read(out, wanted);
            if(count == 0)
            {
                ThrowDamaged();
            }
            this->position += count;
            Report(part, static_cast<quint64>(static_cast<double>(this->position) / static_cast<double>(part.size) * static_cast<double>(part.storedSize)));
        }
        return count;
    }

private:
    void Report(const NPart& part, quint64 done)
    {
        const quint64 limited = std::clamp(done, this->reported, part.storedSize);
        this->monitor.Advance(static_cast<size_t>(limited - this->reported));
        this->reported = limited;
    }

    std::vector<NPart> parts;
    const NPackMonitor& monitor;
    size_t index = 0;
    quint64 position = 0;
    quint64 reported = 0;
    NSourcePtr current;
};

[[nodiscard]] QString ReadText(const NPackInput& input, const NPackItem& item)
{
    QString text = NNameDecoder::Decode(input.Read(item, MAX_TEXT_SIZE));
    text.remove(QChar(QChar::ByteOrderMark));
    text.remove(QLatin1Char('\r'));
    return text;
}

[[nodiscard]] bool IsSame(const NSoundFormat& first, const NSoundFormat& second)
{
    return first.rate == second.rate && first.channels == second.channels && first.bits == second.bits && first.isFloat == second.isFloat && first.isDsd == second.isDsd;
}

}

NSoundInput::NSoundInput(const NPackJob& job, const NPackInput& input)
    : input(input)
{
    AddParts(job);
    ReadTags(job);
    ReadTracks(job);
}

QList<NPackSlot> NSoundInput::GetSlots()
{
    QList<NPackSlot> places{
        { SOUND, NSlotKind::FILES, GetPatterns(), true, {}, {} },
        { TAGS, NSlotKind::ONE_FILE, { QStringLiteral("tags.txt") }, false, {}, {} },
        { CHAPTERS, NSlotKind::ONE_FILE, { QStringLiteral("chapters.txt") }, false, {}, {} },
        { TRACK_LIST, NSlotKind::ONE_FILE, { QStringLiteral("*.cue") }, false, {}, {} },
        { LYRICS, NSlotKind::ONE_FILE, { QStringLiteral("*.lrc"), QStringLiteral("*.txt") }, false, {}, {} },
        { PICTURES, NSlotKind::FILES, { QStringLiteral("*.jpg"), QStringLiteral("*.jpeg"), QStringLiteral("*.png"), QStringLiteral("*.gif"), QStringLiteral("*.bmp"), QStringLiteral("*.webp") }, false, {}, {} }
    };
    for(const NTextSlot& text : TEXT_SLOTS)
    {
        places.push_back({ text.key, NSlotKind::ONE_TEXT, {}, false, {}, {} });
    }
    return places;
}

QStringList NSoundInput::GetPatterns()
{
    QStringList patterns;
    for(const char* const suffix : { "wav", "rf64", "w64", "aiff", "aif", "aifc", "au", "snd", "caf", "flac", "ape", "wv", "tta", "m4a", "shn", "dsf", "dff", "mp3", "mp2", "mp1", "aac", "ogg", "oga", "opus" })
    {
        patterns.push_back(QStringLiteral("*.") + QLatin1StringView(suffix));
    }
    return patterns;
}

NAudioContent NSoundInput::OpenFile(const NPackItem& item)
{
    std::optional<NAudioContent> content = NAudioFormat::Find(std::make_shared<NFileReader>(item.source));
    if(!content || (!content->sound && !content->dsd))
    {
        ThrowUnsupported(item.path + QLatin1Char(' ') + (content ? content->codec : QString()));
    }
    return std::move(*content);
}

QString NSoundInput::GetTitle(const QString& path)
{
    static const QRegularExpression NUMBERED(QStringLiteral("^(?:track-?\\d+$|\\d{1,3}(?:\\s*[-.]\\s*|\\s+))"), QRegularExpression::CaseInsensitiveOption);
    QString title = QFileInfo(path).completeBaseName();
    title.remove(NUMBERED);
    return title;
}

quint64 NSoundInput::CountSamples(const NSound& sound)
{
    constexpr size_t BUFFER_SIZE = 1024 * 1024;
    std::vector<quint8> buffer(BUFFER_SIZE);
    const NSourcePtr source = sound.open();
    quint64 size = 0;
    for(size_t count = source->Read(buffer.data(), buffer.size()); count > 0; count = source->Read(buffer.data(), buffer.size()))
    {
        size += count;
    }
    return size / sound.format.GetFrameSize();
}

void NSoundInput::AddParts(const NPackJob& job)
{
    for(const NPackItem& item : job.GetFiles(SOUND))
    {
        NPart part{ item, OpenFile(item), 0 };
        const NPart* const first = this->parts.empty() ? nullptr : &this->parts.front();
        if(part.content.sound)
        {
            const bool isRight = !first || (first->content.sound && IsSame(first->content.sound->format, part.content.sound->format));
            if(!isRight)
            {
                ThrowUnsupported(item.path); // All parts have to have the same kind of samples.
            }
            part.count = part.content.sound->count ? *part.content.sound->count : CountSamples(*part.content.sound);
        }
        else
        {
            const bool isRight = !first || (first->content.dsd && first->content.dsd->rate == part.content.dsd->rate && first->content.dsd->channels == part.content.dsd->channels);
            if(!isRight)
            {
                ThrowUnsupported(item.path);
            }
            part.count = part.content.dsd->count;
        }
        this->count += part.count;
        this->parts.push_back(std::move(part));
    }
    if(this->parts.empty())
    {
        throw NArchiveError(NArchiveErrorKind::EMPTY_SLOT, SOUND);
    }
    if(this->parts.front().content.dsd)
    {
        this->dsd = this->parts.front().content.dsd;
        this->dsd->count = this->count;
        this->dsd->open = [this](quint64 start)
        {
            std::vector<NJoinedSound::NPart> joined;
            for(const NPart& part : this->parts)
            {
                joined.push_back({ [open = part.content.dsd->open]
                                   {
                                       NSourcePtr source = open(0);
                                       return source;
                                   },
                                   part.count * this->dsd->channels, part.item.size });
            }
            NSourcePtr source = std::make_unique<NJoinedSound>(std::move(joined), this->input.GetMonitor());
            source->Skip(start * this->dsd->channels);
            return source;
        };
    }
}

// The texts of a single file stay, unless there are new ones.
void NSoundInput::ReadTags(const NPackJob& job)
{
    static const QRegularExpression LINE(QStringLiteral("^([^=\\n]{1,64})=(.*)$"));
    if(this->parts.size() == 1)
    {
        this->tags = this->parts.front().content.tags;
    }
    const NPackItem* const list = job.FindFile(TAGS);
    if(list)
    {
        std::vector<std::pair<QString, QString>> texts;
        for(const QString& line : ReadText(this->input, *list).split(QLatin1Char('\n')))
        {
            const QRegularExpressionMatch match = LINE.match(line);
            if(match.hasMatch())
            {
                texts.emplace_back(match.captured(1).trimmed().toUpper(), match.captured(2));
            }
            else if(!texts.empty())
            {
                texts.back().second += QLatin1Char('\n') + line;
            }
        }
        for(const auto& [name, value] : texts)
        {
            this->tags.Set(name, {});
        }
        for(const auto& [name, value] : texts)
        {
            this->tags.Add(name, value);
        }
    }
    for(const NTextSlot& text : TEXT_SLOTS)
    {
        const QString value = job.values.value(text.key);
        if(!value.trimmed().isEmpty())
        {
            this->tags.Set(text.tag, value);
        }
    }
    const NPackItem* const lyrics = job.FindFile(LYRICS);
    if(lyrics)
    {
        this->tags.Set(QStringLiteral("LYRICS"), ReadText(this->input, *lyrics));
    }
    const QList<NPackItem> pictures = job.GetFiles(PICTURES);
    if(!pictures.isEmpty())
    {
        this->tags.ClearPictures();
    }
    for(const NPackItem& picture : pictures)
    {
        constexpr quint32 COVER = 3;
        const QString name = QFileInfo(picture.path).completeBaseName().section(QLatin1Char('-'), 0, 0);
        const quint32 kind = NSoundTags::GetPictureKind(name);
        // The first picture is the cover, whatever it is called.
        this->tags.AddPicture(this->input.Read(picture, NSoundTags::MAX_SIZE), pictures.size() == 1 && kind == 0 ? COVER : kind);
    }
    const NPackItem* const chapters = job.FindFile(CHAPTERS);
    if(chapters)
    {
        static const QRegularExpression CHAPTER(QStringLiteral("^(\\d+):(\\d+):(\\d+(?:\\.\\d+)?)\\s*(.*)$"));
        for(const QString& line : ReadText(this->input, *chapters).split(QLatin1Char('\n')))
        {
            const QRegularExpressionMatch match = CHAPTER.match(line);
            if(match.hasMatch())
            {
                this->tags.AddChapter(match.captured(1).toDouble() * 3600 + match.captured(2).toDouble() * 60 + match.captured(3).toDouble(), match.captured(4));
            }
        }
    }
}

void NSoundInput::ReadTracks(const NPackJob& job)
{
    const NPackItem* const list = job.FindFile(TRACK_LIST);
    const QString text = list ? ReadText(this->input, *list) : this->tags.GetCue();
    if(this->parts.size() == 1)
    {
        const std::vector<NSoundTrack> listed = NSoundFiles::GetTracks(NCueSheet::Parse(text), 0, GetRate());
        this->tracks = listed.size() > 1 ? listed : this->parts.front().content.tracks;
        return;
    }
    quint64 start = 0;
    for(const NPart& part : this->parts)
    {
        const QString title = part.content.tags.Get(QStringLiteral("TITLE"));
        this->tracks.push_back({ static_cast<int>(this->tracks.size()) + 1, title.isEmpty() ? GetTitle(part.item.path) : title, start });
        start += part.count;
    }
}

quint32 NSoundInput::GetRate() const
{
    return this->dsd ? this->dsd->rate / 8 : GetFormat().rate;
}

void NSoundInput::NeedSamples() const
{
    if(this->dsd)
    {
        ThrowUnsupported(this->parts.front().item.path);
    }
}

void NSoundInput::NeedDsd() const
{
    if(!this->dsd)
    {
        ThrowUnsupported(this->parts.front().item.path);
    }
}

const NSoundFormat& NSoundInput::GetFormat() const
{
    return this->parts.front().content.sound->format;
}

quint64 NSoundInput::GetCount() const
{
    return this->count;
}

quint64 NSoundInput::GetSize() const
{
    return this->count * GetFormat().GetFrameSize();
}

NSourcePtr NSoundInput::Open() const
{
    std::vector<NJoinedSound::NPart> joined;
    for(const NPart& part : this->parts)
    {
        joined.push_back({ part.content.sound->open, part.count * GetFormat().GetFrameSize(), part.item.size });
    }
    NSourcePtr source = std::make_unique<NJoinedSound>(std::move(joined), this->input.GetMonitor());
    return source;
}

bool NSoundInput::HasDsd() const
{
    return this->dsd.has_value();
}

const NDsdSound& NSoundInput::GetDsd() const
{
    return *this->dsd;
}

const NSoundTags& NSoundInput::GetTags() const
{
    return this->tags;
}

const std::vector<NSoundTrack>& NSoundInput::GetTracks() const
{
    return this->tracks;
}

QString NSoundInput::MakeCue(const QString& name) const
{
    if(this->tracks.empty())
    {
        return QString();
    }
    NCueSheet sheet;
    sheet.title = this->tags.Get(QStringLiteral("ALBUM"));
    sheet.artist = this->tags.Get(QStringLiteral("ALBUMARTIST"));
    sheet.artist = sheet.artist.isEmpty() ? this->tags.Get(QStringLiteral("ARTIST")) : sheet.artist;
    sheet.files.push_back({ name, QStringLiteral("WAVE") });
    for(const NSoundTrack& track : this->tracks)
    {
        const quint64 sector = (track.start * NCueSheet::SECTORS_IN_SECOND + GetRate() / 2) / GetRate();
        sheet.tracks.push_back({ track.number, QStringLiteral("AUDIO"), track.title, {}, { { 1, 0, sector } } });
    }
    const QString text = sheet.MakeText();
    return text;
}

void NSoundInput::WriteCue(NFileWriter& out) const
{
    const QString text = MakeCue(QFileInfo(out.GetPath()).fileName());
    if(!text.isEmpty())
    {
        out.AddNeighbor(QStringLiteral("cue")).Write(text.toUtf8());
    }
}

}
