#include "NTagBuilder.h"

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
