#include "NSoundTags.h"

#include <QHash>
#include <QRegularExpression>
#include <QtEndian>

#include "NByteParser.h"
#include "NDocumentFiles.h"
#include "NGamePack.h"
#include "NMemorySource.h"
#include "NNameDecoder.h"
#include "NProgramFile.h"

namespace NoAdZip
{

namespace
{

constexpr qsizetype ID3_HEAD_SIZE = 10;
constexpr quint64 APE_HEAD_SIZE = 32;
constexpr qsizetype OLD_ID3_SIZE = 128;

// ID3 leaves out the highest bit of each byte, so that no size looks like the start of sound.
[[nodiscard]] quint32 ReadShortBytes(const QByteArray& data, qsizetype start)
{
    quint32 value = 0;
    for(qsizetype index = 0; index < 4; index++)
    {
        value = value << 7 | (static_cast<quint8>(data.at(start + index)) & 0x7F);
    }
    return value;
}

// 0 if there is no ID3 tag
[[nodiscard]] quint64 GetId3Size(const QByteArray& head)
{
    constexpr int FOOTER_FLAG = 0x10;
    quint64 size = 0;
    if(head.size() >= ID3_HEAD_SIZE && head.startsWith("ID3") && static_cast<quint8>(head.at(3)) < 0x10)
    {
        const bool hasFooter = (head.at(5) & FOOTER_FLAG) != 0;
        size = static_cast<quint64>(ID3_HEAD_SIZE) * (hasFooter ? 2 : 1) + ReadShortBytes(head, 6);
    }
    return size;
}

enum NTextKind
{
    PLAIN,
    UTF16,
    UTF16_BIG,
    UTF8
};

[[nodiscard]] QString DecodeId3(const QByteArray& data, int kind)
{
    QString text;
    if(kind == UTF16 || kind == UTF16_BIG)
    {
        const bool isBig = data.startsWith("\xFE\xFF") || (kind == UTF16_BIG && !data.startsWith("\xFF\xFE"));
        QByteArray bytes = data;
        for(qsizetype index = 0; index + 1 < bytes.size() && isBig; index += 2)
        {
            std::swap(bytes[index], bytes[index + 1]);
        }
        text = NNameDecoder::DecodeUtf16(bytes);
        text.remove(QChar(QChar::ByteOrderMark));
    }
    else
    {
        text = kind == UTF8 ? QString::fromUtf8(data) : NNameDecoder::Decode(data);
    }
    return text;
}

// Splits a list of texts that end with a zero letter. maxParts: the last part keeps the rest.
[[nodiscard]] QByteArrayList SplitId3(const QByteArray& data, int kind, qsizetype maxParts)
{
    const qsizetype width = kind == UTF16 || kind == UTF16_BIG ? 2 : 1;
    QByteArrayList parts;
    qsizetype start = 0;
    for(qsizetype pos = 0; pos + width <= data.size() && parts.size() + 1 < maxParts; pos += width)
    {
        if(data.at(pos) == '\0' && data.at(pos + width - 1) == '\0')
        {
            parts.push_back(data.mid(start, pos - start));
            start = pos + width;
        }
    }
    parts.push_back(data.mid(start));
    return parts;
}

[[nodiscard]] QString GetId3Name(const QByteArray& id)
{
    static const QHash<QByteArray, QString> NAMES{
        { "TIT1", QStringLiteral("GROUPING") }, { "TIT2", QStringLiteral("TITLE") }, { "TIT3", QStringLiteral("SUBTITLE") }, { "TPE1", QStringLiteral("ARTIST") }, { "TPE2", QStringLiteral("ALBUMARTIST") }, { "TPE3", QStringLiteral("CONDUCTOR") }, { "TALB", QStringLiteral("ALBUM") }, { "TRCK", QStringLiteral("TRACKNUMBER") }, { "TPOS", QStringLiteral("DISCNUMBER") }, { "TDRC", QStringLiteral("DATE") }, { "TYER", QStringLiteral("DATE") }, { "TDOR", QStringLiteral("ORIGINALDATE") }, { "TCON", QStringLiteral("GENRE") }, { "TCOM", QStringLiteral("COMPOSER") }, { "TEXT", QStringLiteral("LYRICIST") }, { "TPUB", QStringLiteral("ORGANIZATION") }, { "TSRC", QStringLiteral("ISRC") }, { "TCOP", QStringLiteral("COPYRIGHT") }, { "TENC", QStringLiteral("ENCODEDBY") }, { "TBPM", QStringLiteral("BPM") }, { "TT1", QStringLiteral("GROUPING") }, { "TT2", QStringLiteral("TITLE") }, { "TT3", QStringLiteral("SUBTITLE") }, { "TP1", QStringLiteral("ARTIST") }, { "TP2", QStringLiteral("ALBUMARTIST") }, { "TP3", QStringLiteral("CONDUCTOR") }, { "TAL", QStringLiteral("ALBUM") }, { "TRK", QStringLiteral("TRACKNUMBER") }, { "TPA", QStringLiteral("DISCNUMBER") }, { "TYE", QStringLiteral("DATE") }, { "TCO", QStringLiteral("GENRE") }, { "TCM", QStringLiteral("COMPOSER") }, { "TXT", QStringLiteral("LYRICIST") }, { "TPB", QStringLiteral("ORGANIZATION") }, { "TRC", QStringLiteral("ISRC") }, { "TCR", QStringLiteral("COPYRIGHT") }, { "TEN", QStringLiteral("ENCODEDBY") }, { "TBP", QStringLiteral("BPM") }
    };
    const QString name = NAMES.value(id, QString::fromLatin1(id));
    return name;
}

// The usual form of words with times: [01:23.45]
[[nodiscard]] QString FormatLyricsTime(quint32 milliseconds)
{
    constexpr quint32 MINUTE = 60'000;
    const QString text = QStringLiteral("[%1:%2.%3]").arg(milliseconds / MINUTE, 2, 10, QLatin1Char('0')).arg(milliseconds % MINUTE / 1000, 2, 10, QLatin1Char('0')).arg(milliseconds % 1000 / 10, 2, 10, QLatin1Char('0'));
    return text;
}

// Their places are the numbers for the use of a picture.
constexpr std::array PICTURE_NAMES{ "picture", "icon", "icon", "cover", "back", "booklet", "disc", "artist", "artist", "conductor", "band", "composer", "lyricist", "location", "recording", "performance", "video", "fish", "illustration", "logo", "publisher" };

// A FLAC picture block as text, which Ogg files use
[[nodiscard]] bool IsPictureName(const QString& name)
{
    return name.compare(QLatin1StringView("METADATA_BLOCK_PICTURE"), Qt::CaseInsensitive) == 0;
}

}

void NSoundTags::Add(const QString& name, const QString& value)
{
    static const QRegularExpression CHAPTER(QStringLiteral("^CHAPTER(\\d+)(NAME)?$"));
    static const QRegularExpression TIME(QStringLiteral("^(\\d+):(\\d+):(\\d+(?:\\.\\d+)?)$"));
    const QString clean = value.trimmed();
    const QString upper = name.toUpper();
    const QRegularExpressionMatch chapter = CHAPTER.match(upper);
    if(clean.isEmpty())
    {
        return;
    }
    if(upper == QLatin1StringView("CUESHEET"))
    {
        this->cue = clean;
    }
    else if(upper == QLatin1StringView("LYRICS") || upper == QLatin1StringView("UNSYNCEDLYRICS") || upper == QLatin1StringView("UNSYNCED LYRICS") || upper == QLatin1StringView("SYNCEDLYRICS"))
    {
        // Words with times come before the ones without.
        const bool hasTimes = this->lyrics.startsWith(QLatin1Char('['));
        this->lyrics = hasTimes ? this->lyrics : clean;
    }
    else if(chapter.hasMatch() && !chapter.captured(2).isEmpty() && !this->chapters.empty())
    {
        this->chapters.back().title = clean;
    }
    else if(chapter.hasMatch() && TIME.match(clean).hasMatch())
    {
        const QRegularExpressionMatch time = TIME.match(clean);
        AddChapter(time.captured(1).toDouble() * 3600 + time.captured(2).toDouble() * 60 + time.captured(3).toDouble(), QString());
    }
    else if(!this->texts.contains(std::pair(upper, clean)))
    {
        this->texts.push_back({ upper, clean });
    }
}

void NSoundTags::Set(const QString& name, const QString& value)
{
    const QString upper = name.toUpper();
    this->texts.removeIf([&upper](const std::pair<QString, QString>& text)
                         {
                             return text.first == upper;
                         });
    this->lyrics = upper == QLatin1StringView("LYRICS") ? QString() : this->lyrics;
    Add(name, value);
}

void NSoundTags::AddPicture(const QByteArray& data, quint32 kind)
{
    const bool isKnown = std::ranges::find(this->pictures, data, &NPicture::data) != this->pictures.end();
    if(!data.isEmpty() && !isKnown)
    {
        this->pictures.push_back({ data, kind });
    }
}

void NSoundTags::AddChapter(double seconds, const QString& title)
{
    constexpr size_t MAX_CHAPTERS = 10'000;
    if(this->chapters.size() < MAX_CHAPTERS)
    {
        this->chapters.push_back({ seconds, title.trimmed() });
    }
}

quint64 NSoundTags::ReadStart(const NFileReader& file)
{
    quint64 start = 0;
    while(true) // some files have more than one
    {
        const quint64 size = GetId3Size(file.Peek(start, static_cast<size_t>(ID3_HEAD_SIZE)));
        if(size == 0 || size > MAX_SIZE || size > file.GetSize() - start)
        {
            break;
        }
        ReadId3(file.ReadBlock(start, size));
        start += size;
    }
    return start;
}

quint64 NSoundTags::ReadEnd(const NFileReader& file)
{
    quint64 end = file.GetSize();
    if(end >= OLD_ID3_SIZE)
    {
        const QByteArray old = file.ReadBlock(end - OLD_ID3_SIZE, OLD_ID3_SIZE);
        if(old.startsWith("TAG"))
        {
            end -= OLD_ID3_SIZE;
            ReadOldId3(old);
        }
    }
    if(end >= APE_HEAD_SIZE)
    {
        constexpr quint64 MARK_SIZE = 8;
        constexpr quint32 HEAD_FLAG = 0x80000000;
        NByteParser footer(file.ReadBlock(end - APE_HEAD_SIZE, APE_HEAD_SIZE));
        if(footer.ReadBytes(MARK_SIZE) == "APETAGEX")
        {
            static_cast<void>(footer.ReadLe32());   // version
            const quint64 size = footer.ReadLe32(); // with the footer
            static_cast<void>(footer.ReadLe32());   // number of items
            const bool hasHead = (footer.ReadLe32() & HEAD_FLAG) != 0;
            if(size >= APE_HEAD_SIZE && size <= std::min(end, MAX_SIZE))
            {
                ReadApe(file.ReadBlock(end - size, size - APE_HEAD_SIZE));
                end -= size;
                end -= hasHead ? std::min(end, APE_HEAD_SIZE) : 0;
            }
        }
    }
    return end;
}

void NSoundTags::ReadOldId3(const QByteArray& data)
{
    constexpr quint64 TEXT_SIZE = 30;
    constexpr quint64 YEAR_SIZE = 4;
    NByteParser parser(data);
    parser.Skip(3);
    const auto add = [this, &parser](const QString& name, quint64 size)
    {
        const QString value = NNameDecoder::Decode(NGamePack::ReadName(parser, size));
        const bool isKnown = std::ranges::find(this->texts, name, &std::pair<QString, QString>::first) != this->texts.end();
        if(!isKnown) // here the texts are cut
        {
            Add(name, value);
        }
    };
    add(QStringLiteral("TITLE"), TEXT_SIZE);
    add(QStringLiteral("ARTIST"), TEXT_SIZE);
    add(QStringLiteral("ALBUM"), TEXT_SIZE);
    add(QStringLiteral("DATE"), YEAR_SIZE);
    add(QStringLiteral("COMMENT"), TEXT_SIZE);
}

void NSoundTags::ReadApe(const QByteArray& data)
{
    constexpr quint64 MIN_ITEM_SIZE = 11;
    constexpr quint32 KIND_MASK = 6;
    constexpr quint32 BINARY = 2;
    static const QHash<QString, QString> NAMES{ { QStringLiteral("TRACK"), QStringLiteral("TRACKNUMBER") }, { QStringLiteral("DISC"), QStringLiteral("DISCNUMBER") }, { QStringLiteral("YEAR"), QStringLiteral("DATE") }, { QStringLiteral("ALBUM ARTIST"), QStringLiteral("ALBUMARTIST") }, { QStringLiteral("PUBLISHER"), QStringLiteral("ORGANIZATION") } };
    NByteParser parser(data);
    while(parser.GetLeft() >= MIN_ITEM_SIZE)
    {
        const quint32 size = parser.ReadLe32();
        const quint32 flags = parser.ReadLe32();
        const QString name = QString::fromLatin1(parser.ReadCString()).toUpper();
        if(size > parser.GetLeft())
        {
            break;
        }
        const QByteArray value = parser.ReadBytes(size);
        if((flags & KIND_MASK) == BINARY || name.startsWith(QLatin1StringView("COVER ART")))
        {
            const qsizetype end = value.indexOf('\0'); // of the file name
            if(name.startsWith(QLatin1StringView("COVER ART")))
            {
                constexpr quint32 FRONT = 3;
                static const QRegularExpression KIND(QStringLiteral("\\((\\w+)"));
                const quint32 kind = GetPictureKind(KIND.match(name).captured(1));
                AddPicture(value.mid(end + 1), kind == 0 ? FRONT : kind);
            }
            continue;
        }
        for(const QByteArray& part : value.split('\0'))
        {
            Add(NAMES.value(name, name), QString::fromUtf8(part));
        }
    }
}

void NSoundTags::ReadId3(const QByteArray& data)
{
    constexpr int UNSYNC_FLAG = 0x80;
    constexpr int EXTENDED_FLAG = 0x40;
    if(GetId3Size(data) == 0)
    {
        return;
    }
    const int version = data.at(3);
    const int flags = static_cast<quint8>(data.at(5));
    QByteArray body = data.mid(ID3_HEAD_SIZE, ReadShortBytes(data, 6));
    const auto restore = [](QByteArray& bytes)
    {
        // A zero byte was added behind 0xFF, so that the tag does not look like sound.
        bytes.replace(QByteArray("\xFF\x00", 2), QByteArray("\xFF", 1));
    };
    if((flags & UNSYNC_FLAG) != 0 && version < 4)
    {
        restore(body);
    }
    qsizetype pos = 0;
    if((flags & EXTENDED_FLAG) != 0 && version >= 3 && body.size() > 4)
    {
        pos = version == 3 ? static_cast<qsizetype>(qFromBigEndian<quint32>(body.constData())) + 4 : static_cast<qsizetype>(ReadShortBytes(body, 0));
    }
    const qsizetype idSize = version < 3 ? 3 : 4;
    const qsizetype headSize = version < 3 ? 6 : 10;
    while(pos + headSize < body.size() && body.at(pos) != '\0')
    {
        const QByteArray id = body.mid(pos, idSize);
        qsizetype size = 0;
        if(version < 3)
        {
            size = static_cast<quint8>(body.at(pos + 3)) << 16 | static_cast<quint8>(body.at(pos + 4)) << 8 | static_cast<quint8>(body.at(pos + 5));
        }
        else
        {
            const quint32 whole = qFromBigEndian<quint32>(body.constData() + pos + 4);
            // iTunes wrote whole numbers for a while. The next frame shows which one is right.
            const qsizetype shorter = ReadShortBytes(body, pos + 4);
            const qsizetype next = pos + headSize + static_cast<qsizetype>(whole);
            const bool isWhole = version == 3 || (whole > 0x7F && next + idSize <= body.size() && body.at(next) >= 'A' && body.at(next) <= 'Z' && (pos + headSize + shorter >= body.size() || body.at(pos + headSize + shorter) < 'A'));
            size = isWhole ? static_cast<qsizetype>(whole) : shorter;
        }
        if(size > body.size() - pos - headSize)
        {
            break;
        }
        QByteArray frame = body.mid(pos + headSize, size);
        if(version >= 3)
        {
            const int detail = static_cast<quint8>(body.at(pos + 9));
            const bool isPacked = (detail & (version == 3 ? 0x80 : 0x08)) != 0;
            const bool isEncrypted = (detail & (version == 3 ? 0x40 : 0x04)) != 0;
            const bool hasGroup = (detail & (version == 3 ? 0x20 : 0x40)) != 0;
            const bool isChanged = version > 3 && (detail & 0x02) != 0;
            const bool hasSize = version == 3 ? isPacked : (detail & 0x01) != 0;
            if(isChanged)
            {
                restore(frame);
            }
            frame = frame.mid((hasGroup ? 1 : 0) + (hasSize ? 4 : 0));
            if(isPacked && !isEncrypted)
            {
                try
                {
                    frame = NGamePack::ReadAll(*NGamePack::OpenZlib(std::make_unique<NMemorySource>(frame)), MAX_SIZE);
                }
                catch(const NArchiveError&)
                {
                    frame.clear();
                }
            }
            frame = isEncrypted ? QByteArray() : frame;
        }
        ReadId3Frame(id, frame);
        pos += headSize + size;
    }
}

void NSoundTags::ReadId3Frame(const QByteArray& id, const QByteArray& data)
{
    constexpr qsizetype LANGUAGE_SIZE = 3;
    if(data.size() < 2)
    {
        return;
    }
    const int kind = data.at(0);
    if(id == "TXXX" || id == "TXX" || id == "WXXX" || id == "WXX")
    {
        const QByteArrayList parts = SplitId3(data.mid(1), kind, 2);
        const bool isLink = id.startsWith('W');
        const QString name = DecodeId3(parts.constFirst(), kind).simplified();
        Add(name.isEmpty() ? QString::fromLatin1(id) : name, DecodeId3(parts.value(1), isLink ? int{ PLAIN } : kind));
    }
    else if(id.startsWith('T'))
    {
        for(const QByteArray& part : SplitId3(data.mid(1), kind, std::numeric_limits<qsizetype>::max()))
        {
            Add(GetId3Name(id), DecodeId3(part, kind));
        }
    }
    else if(id.startsWith('W'))
    {
        Add(QString::fromLatin1(id), DecodeId3(data, PLAIN));
    }
    else if(id == "COMM" || id == "COM" || id == "USLT" || id == "ULT")
    {
        const QByteArrayList parts = SplitId3(data.mid(1 + LANGUAGE_SIZE), kind, 2);
        const QString name = DecodeId3(parts.constFirst(), kind).simplified();
        const bool isComment = id.startsWith('C');
        // iTunes keeps numbers for itself in comments with a name.
        if(!isComment || !name.startsWith(QLatin1StringView("iTun")))
        {
            Add(isComment ? QStringLiteral("COMMENT") : QStringLiteral("LYRICS"), DecodeId3(parts.value(1), kind));
        }
    }
    else if(id == "SYLT" || id == "SLT")
    {
        ReadId3Lyrics(data);
    }
    else if(id == "APIC" || id == "PIC")
    {
        // The kind of file is a text, or three letters in the oldest version.
        const qsizetype end = id == "PIC" ? 3 : data.indexOf('\0', 1);
        if(end >= 0 && end + 2 < data.size())
        {
            AddPicture(SplitId3(data.mid(end + 2), kind, 2).value(1), static_cast<quint8>(data.at(end + 1)));
        }
    }
    else if(id == "CHAP")
    {
        const qsizetype start = data.indexOf('\0') + 1;
        constexpr qsizetype TIMES_SIZE = 16;
        if(start > 0 && data.size() - start >= TIMES_SIZE)
        {
            // Frames of its own hold the title.
            const QByteArray frames = data.mid(start + TIMES_SIZE);
            QString title;
            if(frames.startsWith("TIT2") && frames.size() > ID3_HEAD_SIZE + 1)
            {
                const qsizetype size = static_cast<qsizetype>(ReadShortBytes(frames, 4));
                title = DecodeId3(SplitId3(frames.mid(ID3_HEAD_SIZE + 1, size - 1), frames.at(ID3_HEAD_SIZE), 2).constFirst(), frames.at(ID3_HEAD_SIZE));
            }
            constexpr double MILLISECONDS = 1000;
            AddChapter(qFromBigEndian<quint32>(data.constData() + start) / MILLISECONDS, title);
        }
    }
}

void NSoundTags::ReadId3Lyrics(const QByteArray& data)
{
    constexpr qsizetype HEAD_SIZE = 6;
    constexpr qsizetype TIME_SIZE = 4;
    constexpr char MILLISECONDS = 2;
    if(data.size() <= HEAD_SIZE || data.at(4) != MILLISECONDS)
    {
        return;
    }
    const int kind = data.at(0);
    QByteArray rest = SplitId3(data.mid(HEAD_SIZE), kind, 2).value(1);
    QString text;
    while(!rest.isEmpty())
    {
        const QByteArray word = SplitId3(rest, kind, 2).constFirst();
        const qsizetype end = word.size() + (kind == UTF16 || kind == UTF16_BIG ? 2 : 1);
        if(end + TIME_SIZE > rest.size())
        {
            break;
        }
        text += FormatLyricsTime(qFromBigEndian<quint32>(rest.constData() + end)) + DecodeId3(word, kind).simplified() + QLatin1Char('\n');
        rest = rest.mid(end + TIME_SIZE);
    }
    Add(QStringLiteral("SYNCEDLYRICS"), text);
}

void NSoundTags::ReadVorbis(const QByteArray& data)
{
    NByteParser parser(data);
    static_cast<void>(parser.ReadBytes(parser.ReadLe32())); // the program that made the file
    const quint32 count = parser.ReadLe32();
    NGamePack::CheckCount(count, sizeof(quint32), parser.GetLeft());
    for(quint32 index = 0; index < count; index++)
    {
        const QByteArray item = parser.ReadBytes(parser.ReadLe32());
        const qsizetype equal = item.indexOf('=');
        const QString name = QString::fromLatin1(item.left(std::max<qsizetype>(equal, 0)));
        if(IsPictureName(name))
        {
            ReadFlacPicture(QByteArray::fromBase64(item.mid(equal + 1)));
        }
        else if(name.compare(QLatin1StringView("COVERART"), Qt::CaseInsensitive) == 0)
        {
            constexpr quint32 FRONT = 3;
            AddPicture(QByteArray::fromBase64(item.mid(equal + 1)), FRONT);
        }
        else if(equal > 0)
        {
            Add(name, QString::fromUtf8(item.mid(equal + 1)));
        }
    }
}

void NSoundTags::ReadFlacPicture(const QByteArray& data)
{
    constexpr quint64 DETAILS_SIZE = 16; // the size and the colors
    NByteParser parser(data);
    const quint32 kind = parser.ReadBe32();
    const QByteArray type = parser.ReadBytes(parser.ReadBe32());
    parser.Skip(parser.ReadBe32()); // description
    parser.Skip(DETAILS_SIZE);
    const QByteArray picture = parser.ReadBytes(parser.ReadBe32());
    if(type != "-->") // the address of a picture
    {
        AddPicture(picture, kind);
    }
}

QString NSoundTags::Get(const QString& name) const
{
    const auto found = std::ranges::find(this->texts, name, &std::pair<QString, QString>::first);
    const QString value = found == this->texts.end() ? QString() : found->second;
    return value;
}

const QString& NSoundTags::GetCue() const
{
    return this->cue;
}

const std::vector<NSoundTags::NChapter>& NSoundTags::GetChapters() const
{
    return this->chapters;
}

const QList<std::pair<QString, QString>>& NSoundTags::GetTexts() const
{
    return this->texts;
}

const std::vector<NSoundTags::NPicture>& NSoundTags::GetPictures() const
{
    return this->pictures;
}

const QString& NSoundTags::GetLyrics() const
{
    return this->lyrics;
}

void NSoundTags::ClearPictures()
{
    this->pictures.clear();
}

QString NSoundTags::FormatTime(double seconds)
{
    constexpr qint64 SECOND = 1000;
    constexpr qint64 MINUTE = 60 * SECOND;
    constexpr qint64 HOUR = 60 * MINUTE;
    constexpr double MAX_SECONDS = 1e9;
    const qint64 time = static_cast<qint64>(std::clamp(seconds, 0.0, MAX_SECONDS) * SECOND);
    const QString text = QStringLiteral("%1:%2:%3.%4").arg(time / HOUR, 2, 10, QLatin1Char('0')).arg(time % HOUR / MINUTE, 2, 10, QLatin1Char('0')).arg(time % MINUTE / SECOND, 2, 10, QLatin1Char('0')).arg(time % SECOND, 3, 10, QLatin1Char('0'));
    return text;
}

QString NSoundTags::GetPictureName(quint32 kind)
{
    const QString name = QString::fromLatin1(kind < PICTURE_NAMES.size() ? PICTURE_NAMES[kind] : PICTURE_NAMES[0]);
    return name;
}

quint32 NSoundTags::GetPictureKind(const QString& name)
{
    const auto found = std::ranges::find(PICTURE_NAMES, name.toLower().toLatin1(), [](const char* known)
                                         {
                                             return QByteArray(known);
                                         });
    return found == PICTURE_NAMES.end() ? 0 : static_cast<quint32>(found - PICTURE_NAMES.begin());
}

void NSoundTags::AddFiles(NPackedReader& reader, const NFileReaderPtr& file, const QString& name) const
{
    QStringList names;
    for(const NPicture& picture : this->pictures)
    {
        const QString kind = GetPictureName(picture.kind);
        const qsizetype number = names.count(kind) + 1;
        names.push_back(kind);
        const NFileReaderPtr view = NDocumentFiles::Wrap(file, picture.data);
        const QString guessed = NProgramFile::GuessSuffix(*view, { 0, view->GetSize() });
        const QString suffix = guessed == QLatin1StringView("bin") && picture.data.startsWith("BM") ? QStringLiteral("bmp") : guessed;
        NGamePack::AddText(reader, (number == 1 ? kind : QStringLiteral("%1-%2").arg(kind).arg(number)) + QLatin1Char('.') + suffix, picture.data);
    }
    QString list;
    for(const auto& [key, value] : this->texts)
    {
        list += key + QLatin1Char('=') + value + QLatin1Char('\n');
    }
    NDocumentFiles::AddText(reader, QStringLiteral("tags.txt"), list);
    const bool hasTimes = this->lyrics.startsWith(QLatin1Char('['));
    NDocumentFiles::AddText(reader, hasTimes ? name + QStringLiteral(".lrc") : QStringLiteral("lyrics.txt"), this->lyrics);
    NDocumentFiles::AddText(reader, name + QStringLiteral(".cue"), this->cue);
    QString times;
    for(const NChapter& chapter : this->chapters)
    {
        times += FormatTime(chapter.seconds) + QLatin1Char(' ') + chapter.title + QLatin1Char('\n');
    }
    NDocumentFiles::AddText(reader, QStringLiteral("chapters.txt"), times);
}

}
