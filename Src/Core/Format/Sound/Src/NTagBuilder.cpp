#include "NTagBuilder.h"

#include <QHash>

#include "NByteBuilder.h"

namespace NoAdZip
{

namespace
{

constexpr quint8 UTF8_TEXT = 3;

struct NTagName
{
    const char* id;
    QLatin1StringView name;
};

[[nodiscard]] QByteArray ToBytes(const NByteBuilder& bytes)
{
    return QByteArray(reinterpret_cast<const char*>(bytes.GetBytes().data()), static_cast<qsizetype>(bytes.GetBytes().size()));
}

// Seven bits in each byte
[[nodiscard]] quint32 MakeShortBytes(qsizetype size)
{
    constexpr qsizetype MAX_SIZE = 1 << 28;
    if(size >= MAX_SIZE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    const quint32 value = static_cast<quint32>(size);
    return (value & 0x7F) | (value & 0x3F80) << 1 | (value & 0x1FC000) << 2 | (value & 0xFE00000) << 3;
}

[[nodiscard]] QByteArray MakeFrame(const QByteArray& id, const QByteArray& content)
{
    NByteBuilder frame;
    frame.AddBytes(id);
    frame.AddBe(MakeShortBytes(content.size()));
    frame.AddBe(quint16{ 0 });
    frame.AddBytes(content);
    const QByteArray bytes = ToBytes(frame);
    return bytes;
}

[[nodiscard]] QByteArray MakeTextFrame(const QByteArray& id, const QString& text)
{
    return MakeFrame(id, static_cast<char>(UTF8_TEXT) + text.toUtf8());
}

// Texts with a language. It is not known here.
[[nodiscard]] QByteArray MakeLongFrame(const QByteArray& id, const QString& text)
{
    return MakeFrame(id, static_cast<char>(UTF8_TEXT) + QByteArrayLiteral("und\0") + text.toUtf8());
}

[[nodiscard]] QByteArray MakeChapters(const std::vector<NSoundTags::NChapter>& chapters)
{
    constexpr quint32 NO_PLACE = 0xFFFFFFFF;
    constexpr double MILLISECONDS = 1000;
    constexpr char IS_TOP_AND_ORDERED = 3;
    constexpr size_t MAX_CHAPTERS = 255;
    const size_t count = std::min(chapters.size(), MAX_CHAPTERS);
    QByteArray frames;
    QByteArray names;
    for(size_t index = 0; index < count; index++)
    {
        const QByteArray name = "ch" + QByteArray::number(index) + '\0';
        const quint32 start = static_cast<quint32>(chapters[index].seconds * MILLISECONDS);
        NByteBuilder content;
        content.AddBytes(name);
        content.AddBe(start);
        content.AddBe(index + 1 < count ? static_cast<quint32>(chapters[index + 1].seconds * MILLISECONDS) : start);
        content.AddBe(NO_PLACE);
        content.AddBe(NO_PLACE);
        content.AddBytes(MakeTextFrame("TIT2", chapters[index].title));
        frames += MakeFrame("CHAP", ToBytes(content));
        names += name;
    }
    if(count > 0)
    {
        frames = MakeFrame("CTOC", QByteArrayLiteral("toc\0") + IS_TOP_AND_ORDERED + static_cast<char>(count) + names) + frames;
    }
    return frames;
}

}

QString NTagBuilder::GetImageType(const QByteArray& picture)
{
    QString type = QStringLiteral("image/jpeg");
    if(picture.startsWith("\x89PNG"))
    {
        type = QStringLiteral("image/png");
    }
    else if(picture.startsWith("GIF8"))
    {
        type = QStringLiteral("image/gif");
    }
    else if(picture.startsWith("BM"))
    {
        type = QStringLiteral("image/bmp");
    }
    else if(picture.startsWith("RIFF"))
    {
        type = QStringLiteral("image/webp");
    }
    return type;
}

QByteArray NTagBuilder::MakeId3(const NSoundTags& tags)
{
    static constexpr std::array NAMES{
        NTagName{ "TIT1", QLatin1StringView("GROUPING") }, NTagName{ "TIT2", QLatin1StringView("TITLE") }, NTagName{ "TIT3", QLatin1StringView("SUBTITLE") }, NTagName{ "TPE1", QLatin1StringView("ARTIST") }, NTagName{ "TPE2", QLatin1StringView("ALBUMARTIST") }, NTagName{ "TPE3", QLatin1StringView("CONDUCTOR") }, NTagName{ "TALB", QLatin1StringView("ALBUM") }, NTagName{ "TRCK", QLatin1StringView("TRACKNUMBER") }, NTagName{ "TPOS", QLatin1StringView("DISCNUMBER") }, NTagName{ "TDRC", QLatin1StringView("DATE") }, NTagName{ "TDOR", QLatin1StringView("ORIGINALDATE") }, NTagName{ "TCON", QLatin1StringView("GENRE") }, NTagName{ "TCOM", QLatin1StringView("COMPOSER") }, NTagName{ "TEXT", QLatin1StringView("LYRICIST") }, NTagName{ "TPUB", QLatin1StringView("ORGANIZATION") }, NTagName{ "TSRC", QLatin1StringView("ISRC") }, NTagName{ "TCOP", QLatin1StringView("COPYRIGHT") }, NTagName{ "TENC", QLatin1StringView("ENCODEDBY") }, NTagName{ "TBPM", QLatin1StringView("BPM") }
    };
    // Several values of the same kind are in one frame.
    QMap<QString, QStringList> values;
    QStringList order;
    for(const auto& [name, value] : tags.GetTexts())
    {
        if(!values.contains(name))
        {
            order.push_back(name);
        }
        values[name].push_back(value);
    }
    QByteArray frames;
    for(const QString& name : order)
    {
        const auto known = std::ranges::find_if(NAMES, [&name](const NTagName& candidate)
                                                {
                                                    return candidate.name == name;
                                                });
        const QString joined = values.value(name).join(QChar(QChar::Null));
        const bool isId = name.size() == 4 && name.startsWith(QLatin1Char('T')) && name != QLatin1StringView("TXXX");
        if(known != NAMES.end())
        {
            frames += MakeTextFrame(known->id, joined);
        }
        else if(name == QLatin1StringView("COMMENT"))
        {
            for(const QString& value : values.value(name))
            {
                frames += MakeLongFrame("COMM", value);
            }
        }
        else if(isId)
        {
            frames += MakeTextFrame(name.toLatin1(), joined);
        }
        else
        {
            frames += MakeFrame("TXXX", static_cast<char>(UTF8_TEXT) + name.toUtf8() + '\0' + joined.toUtf8());
        }
    }
    if(!tags.GetLyrics().isEmpty())
    {
        frames += MakeLongFrame("USLT", tags.GetLyrics());
    }
    for(const NSoundTags::NPicture& picture : tags.GetPictures())
    {
        frames += MakeFrame("APIC", static_cast<char>(UTF8_TEXT) + GetImageType(picture.data).toLatin1() + '\0' + static_cast<char>(picture.kind) + '\0' + picture.data);
    }
    frames += MakeChapters(tags.GetChapters());
    if(frames.isEmpty())
    {
        return frames;
    }
    NByteBuilder tag;
    tag.AddBytes(QByteArrayLiteral("ID3\x04\0\0"));
    tag.AddBe(MakeShortBytes(frames.size()));
    tag.AddBytes(frames);
    const QByteArray bytes = ToBytes(tag);
    return bytes;
}

QByteArray NTagBuilder::MakeVorbis(const NSoundTags& tags, const QString& cue, bool hasPictures)
{
    NByteBuilder list;
    quint32 count = 0;
    const auto add = [&list, &count](const QString& name, const QByteArray& value)
    {
        QByteArray item = name.toLatin1();
        item.removeIf([](char letter)
                      {
                          return letter < ' ' || letter > '}' || letter == '=';
                      });
        if(!item.isEmpty() && !value.isEmpty())
        {
            item += '=' + value;
            list.AddLe(static_cast<quint32>(item.size()));
            list.AddBytes(item);
            count++;
        }
    };
    for(const auto& [name, value] : tags.GetTexts())
    {
        add(name, value.toUtf8());
    }
    add(QStringLiteral("LYRICS"), tags.GetLyrics().toUtf8());
    add(QStringLiteral("CUESHEET"), cue.toUtf8());
    int number = 0;
    for(const NSoundTags::NChapter& chapter : tags.GetChapters())
    {
        const QString name = QStringLiteral("CHAPTER%1").arg(++number, 3, 10, QLatin1Char('0'));
        add(name, NSoundTags::FormatTime(chapter.seconds).toUtf8());
        add(name + QStringLiteral("NAME"), chapter.title.toUtf8());
    }
    for(const NSoundTags::NPicture& picture : tags.GetPictures())
    {
        add(QStringLiteral("METADATA_BLOCK_PICTURE"), hasPictures ? MakeFlacPicture(picture).toBase64() : QByteArray());
    }
    const QByteArray program = QByteArrayLiteral("NoAdZip");
    NByteBuilder block;
    block.AddLe(static_cast<quint32>(program.size()));
    block.AddBytes(program);
    block.AddLe(count);
    block.AddBytes(list.GetBytes());
    const QByteArray bytes = ToBytes(block);
    return bytes;
}

QByteArray NTagBuilder::MakeApe(const NSoundTags& tags, const QString& cue)
{
    constexpr quint32 VERSION = 2000;
    constexpr quint32 HEAD_SIZE = 32;
    constexpr quint32 HAS_HEAD = 0x80000000;
    constexpr quint32 IS_HEAD = 0x20000000;
    constexpr quint32 BINARY = 2;
    constexpr qsizetype MIN_NAME_SIZE = 2;
    static const QHash<QString, QString> NAMES{ { QStringLiteral("TRACKNUMBER"), QStringLiteral("Track") }, { QStringLiteral("DISCNUMBER"), QStringLiteral("Disc") }, { QStringLiteral("DATE"), QStringLiteral("Year") }, { QStringLiteral("ALBUMARTIST"), QStringLiteral("Album Artist") }, { QStringLiteral("ORGANIZATION"), QStringLiteral("Publisher") } };
    NByteBuilder list;
    quint32 count = 0;
    QStringList used;
    const auto add = [&list, &count, &used](const QString& name, const QByteArray& value, quint32 flags)
    {
        QByteArray key = name.toLatin1();
        key.removeIf([](char letter)
                     {
                         return letter < ' ' || letter > '~';
                     });
        if(key.size() >= MIN_NAME_SIZE && !value.isEmpty() && !used.contains(name, Qt::CaseInsensitive))
        {
            list.AddLe(static_cast<quint32>(value.size()));
            list.AddLe(flags);
            list.AddBytes(key);
            list.AddU8(0);
            list.AddBytes(value);
            used.push_back(name);
            count++;
        }
    };
    for(const auto& [name, unused] : tags.GetTexts())
    {
        QByteArrayList values; // each name can only come once
        for(const auto& [other, value] : tags.GetTexts())
        {
            if(other == name)
            {
                values.push_back(value.toUtf8());
            }
        }
        add(NAMES.value(name, name.left(1) + name.mid(1).toLower()), values.join('\0'), 0);
    }
    add(QStringLiteral("Lyrics"), tags.GetLyrics().toUtf8(), 0);
    add(QStringLiteral("Cuesheet"), cue.toUtf8(), 0);
    int number = 0;
    for(const NSoundTags::NChapter& chapter : tags.GetChapters())
    {
        const QString name = QStringLiteral("CHAPTER%1").arg(++number, 3, 10, QLatin1Char('0'));
        add(name, NSoundTags::FormatTime(chapter.seconds).toUtf8(), 0);
        add(name + QStringLiteral("NAME"), chapter.title.toUtf8(), 0);
    }
    for(const NSoundTags::NPicture& picture : tags.GetPictures())
    {
        constexpr quint32 FRONT = 3;
        const QString kind = picture.kind == FRONT ? QStringLiteral("front") : NSoundTags::GetPictureName(picture.kind);
        const QString suffix = GetImageType(picture.data).section(QLatin1Char('/'), 1).replace(QStringLiteral("jpeg"), QStringLiteral("jpg"));
        QString name = QStringLiteral("Cover Art (%1)").arg(kind.left(1).toUpper() + kind.mid(1));
        for(int copy = 2; used.contains(name, Qt::CaseInsensitive); copy++)
        {
            name = QStringLiteral("Cover Art (%1 %2)").arg(kind.left(1).toUpper() + kind.mid(1)).arg(copy);
        }
        add(name, kind.toUtf8() + '.' + suffix.toUtf8() + '\0' + picture.data, BINARY);
    }
    if(count == 0)
    {
        return QByteArray();
    }
    NByteBuilder tag;
    const auto addEdge = [&tag, &list, count](quint32 flags)
    {
        tag.AddBytes(QByteArrayLiteral("APETAGEX"));
        tag.AddLe(VERSION);
        tag.AddLe(static_cast<quint32>(list.GetBytes().size()) + HEAD_SIZE);
        tag.AddLe(count);
        tag.AddLe(flags);
        tag.AddLe(quint64{ 0 });
    };
    addEdge(HAS_HEAD | IS_HEAD);
    tag.AddBytes(list.GetBytes());
    addEdge(HAS_HEAD);
    const QByteArray bytes = ToBytes(tag);
    return bytes;
}

QByteArray NTagBuilder::MakeFlacPicture(const NSoundTags::NPicture& picture)
{
    constexpr size_t DETAILS_SIZE = 16; // the size and the colors, which readers take from the picture
    const QByteArray type = GetImageType(picture.data).toLatin1();
    NByteBuilder block;
    block.AddBe(picture.kind);
    block.AddBe(static_cast<quint32>(type.size()));
    block.AddBytes(type);
    block.AddBe(quint32{ 0 }); // description
    block.AddBytes(std::array<quint8, DETAILS_SIZE>{});
    block.AddBe(static_cast<quint32>(picture.data.size()));
    block.AddBytes(picture.data);
    const QByteArray bytes = ToBytes(block);
    return bytes;
}

QByteArray NTagBuilder::MakeWavTexts(const NSoundTags& tags)
{
    static constexpr std::array NAMES{
        NTagName{ "INAM", QLatin1StringView("TITLE") }, NTagName{ "IART", QLatin1StringView("ARTIST") }, NTagName{ "IPRD", QLatin1StringView("ALBUM") }, NTagName{ "ICRD", QLatin1StringView("DATE") }, NTagName{ "IGNR", QLatin1StringView("GENRE") }, NTagName{ "ICMT", QLatin1StringView("COMMENT") }, NTagName{ "ITRK", QLatin1StringView("TRACKNUMBER") }, NTagName{ "ICOP", QLatin1StringView("COPYRIGHT") }, NTagName{ "ISFT", QLatin1StringView("ENCODER") }
    };
    NByteBuilder list;
    list.AddBytes(QByteArrayLiteral("INFO"));
    for(const NTagName& known : NAMES)
    {
        const QByteArray value = tags.Get(known.name).toUtf8();
        if(!value.isEmpty())
        {
            list.AddBytes(QByteArray(known.id));
            list.AddLe(static_cast<quint32>(value.size() + 1));
            list.AddBytes(value);
            list.AddU8(0);
            list.Pad(2);
        }
    }
    constexpr size_t EMPTY_SIZE = 4;
    return list.GetBytes().size() == EMPTY_SIZE ? QByteArray() : ToBytes(list);
}

}
