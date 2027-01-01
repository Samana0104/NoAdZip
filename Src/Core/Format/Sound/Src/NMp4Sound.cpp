#include "NMp4Sound.h"

#include "NByteBuilder.h"
#include "NPackField.h"
#include "NTagBuilder.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 ONE = 1U << 16;
constexpr quint64 LONG_HEAD_SIZE = 16;

// The first bytes of all files. Their size has to stay the same.
[[nodiscard]] QByteArray MakeStart()
{
    const QByteArray start = NMp4Sound::MakeBox("ftyp", QByteArrayLiteral("M4A \0\0\2\0M4A mp42isom"));
    return start;
}

[[nodiscard]] QByteArray ToBytes(const NByteBuilder& bytes)
{
    return QByteArray(reinterpret_cast<const char*>(bytes.GetBytes().data()), static_cast<qsizetype>(bytes.GetBytes().size()));
}

[[nodiscard]] QByteArray ToWord(quint32 value)
{
    NByteBuilder bytes;
    bytes.AddBe(value);
    const QByteArray word = ToBytes(bytes);
    return word;
}

// Boxes with a version and flags
[[nodiscard]] QByteArray MakeFullBox(const QByteArray& kind, const QByteArray& content, quint32 flags = 0)
{
    const QByteArray box = NMp4Sound::MakeBox(kind, ToWord(flags) + content);
    return box;
}

[[nodiscard]] QByteArray MakeValue(const QByteArray& value, quint32 kind)
{
    const QByteArray box = NMp4Sound::MakeBox("data", ToWord(kind) + ToWord(0) + value);
    return box;
}

// The form of iTunes
[[nodiscard]] QByteArray MakeTags(const NSoundTags& tags, const QString& cue)
{
    struct NTagName
    {
        const char* id;
        QLatin1StringView name;
    };
    // The first letter of most names is a copyright sign.
    static constexpr std::array NAMES{
        NTagName{ "\251nam", QLatin1StringView("TITLE") }, NTagName{ "\251ART", QLatin1StringView("ARTIST") }, NTagName{ "\251alb", QLatin1StringView("ALBUM") }, NTagName{ "aART", QLatin1StringView("ALBUMARTIST") }, NTagName{ "\251day", QLatin1StringView("DATE") }, NTagName{ "\251gen", QLatin1StringView("GENRE") }, NTagName{ "\251wrt", QLatin1StringView("COMPOSER") }, NTagName{ "\251cmt", QLatin1StringView("COMMENT") }, NTagName{ "\251too", QLatin1StringView("ENCODER") }, NTagName{ "\251grp", QLatin1StringView("GROUPING") }, NTagName{ "cprt", QLatin1StringView("COPYRIGHT") }, NTagName{ "desc", QLatin1StringView("DESCRIPTION") }
    };
    constexpr quint32 TEXT = 1;
    constexpr quint32 JPEG = 13;
    constexpr quint32 PNG = 14;
    constexpr quint32 BMP = 27;
    QByteArray items;
    const auto addOther = [&items](const QString& name, const QString& value)
    {
        items += NMp4Sound::MakeBox("----", MakeFullBox("mean", "com.apple.iTunes") + MakeFullBox("name", name.toUtf8()) + MakeValue(value.toUtf8(), TEXT));
    };
    QMap<QString, QStringList> values;
    for(const auto& [name, value] : tags.GetTexts())
    {
        values[name].push_back(value);
    }
    for(const auto& [name, list] : values.asKeyValueRange())
    {
        const auto known = std::ranges::find(NAMES, name, &NTagName::name);
        const bool isNumber = name == QLatin1StringView("TRACKNUMBER") || name == QLatin1StringView("DISCNUMBER");
        if(known != NAMES.end())
        {
            items += NMp4Sound::MakeBox(known->id, MakeValue(list.join(QStringLiteral("; ")).toUtf8(), TEXT));
        }
        else if(isNumber && list.front().section(QLatin1Char('/'), 0, 0).toUShort() > 0)
        {
            NByteBuilder numbers;
            numbers.AddBe(quint16{ 0 });
            numbers.AddBe(static_cast<quint16>(list.front().section(QLatin1Char('/'), 0, 0).toUShort()));
            numbers.AddBe(static_cast<quint16>(list.front().section(QLatin1Char('/'), 1, 1).toUShort()));
            numbers.AddBe(quint16{ 0 });
            const bool isTrack = name.startsWith(QLatin1Char('T'));
            items += NMp4Sound::MakeBox(isTrack ? "trkn" : "disk", MakeValue(ToBytes(numbers).first(isTrack ? 8 : 6), 0));
        }
        else
        {
            addOther(name, list.join(QStringLiteral("; ")));
        }
    }
    if(!tags.GetLyrics().isEmpty())
    {
        items += NMp4Sound::MakeBox("\251lyr", MakeValue(tags.GetLyrics().toUtf8(), TEXT));
    }
    if(!cue.isEmpty())
    {
        addOther(QStringLiteral("CUESHEET"), cue);
    }
    QByteArray pictures;
    for(const NSoundTags::NPicture& picture : tags.GetPictures())
    {
        const quint32 kind = picture.data.startsWith("\x89PNG") ? PNG : picture.data.startsWith("BM") ? BMP
                                                                                                      : JPEG;
        pictures += MakeValue(picture.data, kind);
    }
    items += pictures.isEmpty() ? QByteArray() : NMp4Sound::MakeBox("covr", pictures);
    if(items.isEmpty())
    {
        return items;
    }
    const QByteArray handler = MakeFullBox("hdlr", ToWord(0) + "mdirappl" + QByteArray(9, '\0'));
    const QByteArray box = MakeFullBox("meta", handler + NMp4Sound::MakeBox("ilst", items));
    return box;
}

// The form of Nero
[[nodiscard]] QByteArray MakeChapters(const std::vector<NSoundTags::NChapter>& chapters)
{
    constexpr double UNITS = 1e7; // in a second
    constexpr quint32 VERSION = 1U << 24;
    constexpr size_t MOST = 255;
    const size_t count = std::min(chapters.size(), MOST);
    if(count == 0)
    {
        return QByteArray();
    }
    NByteBuilder list;
    list.AddBe(quint32{ 0 });
    list.AddU8(static_cast<quint8>(count));
    for(const NSoundTags::NChapter& chapter : std::span(chapters).first(count))
    {
        QString title = chapter.title;
        while(title.toUtf8().size() > static_cast<qsizetype>(MOST))
        {
            title.chop(1);
        }
        const QByteArray text = title.toUtf8();
        list.AddBe(static_cast<quint64>(chapter.seconds * UNITS));
        list.AddU8(static_cast<quint8>(text.size()));
        list.AddBytes(text);
    }
    const QByteArray box = MakeFullBox("chpl", ToBytes(list), VERSION);
    return box;
}

[[nodiscard]] QByteArray MakeTables(const NMp4Sound::NTrack& track, quint64 start)
{
    constexpr quint32 PACKETS_IN_GROUP = 16;
    const quint32 packetCount = static_cast<quint32>(track.sizes.size());
    NByteBuilder sound;
    sound.AddBytes(QByteArray(6, '\0'));
    sound.AddBe(quint16{ 1 }); // the data is in this file
    sound.AddBe(quint64{ 0 });
    sound.AddBe(static_cast<quint16>(track.channels));
    sound.AddBe(static_cast<quint16>(track.bits));
    sound.AddBe(quint32{ 0 });
    sound.AddBe(track.rate < ONE ? track.rate << 16 : 0); // the codec knows higher ones
    sound.AddBytes(track.setup);

    // All packets have the same length, but not the last one.
    const quint64 total = track.count + track.skipped;
    const quint32 last = packetCount == 0 ? 0 : static_cast<quint32>(std::min<quint64>(track.blockSize, total - std::min(total, quint64{ packetCount - 1 } * track.blockSize)));
    NByteBuilder times;
    times.AddBe(packetCount == 0 ? 0U : packetCount == 1 || last == track.blockSize ? 1U
                                                                                    : 2U);
    if(packetCount > 1 && last != track.blockSize)
    {
        times.AddBe(packetCount - 1);
        times.AddBe(track.blockSize);
    }
    if(packetCount > 0)
    {
        times.AddBe(last == track.blockSize ? packetCount : 1);
        times.AddBe(last);
    }

    NByteBuilder groups;
    const quint32 groupCount = (packetCount + PACKETS_IN_GROUP - 1) / PACKETS_IN_GROUP;
    const quint32 rest = packetCount % PACKETS_IN_GROUP;
    const bool hasRest = rest != 0 && groupCount > 1;
    groups.AddBe(groupCount == 0 ? 0U : hasRest ? 2U
                                                : 1U);
    if(groupCount > 0)
    {
        groups.AddBe(quint32{ 1 });
        groups.AddBe(groupCount == 1 ? packetCount : PACKETS_IN_GROUP);
        groups.AddBe(quint32{ 1 });
    }
    if(hasRest)
    {
        groups.AddBe(groupCount);
        groups.AddBe(rest);
        groups.AddBe(quint32{ 1 });
    }
    // Packets of one size need no list, and some programs do not read a list of a single packet.
    const bool hasOneSize = packetCount > 0 && std::ranges::all_of(track.sizes, [&track](quint32 size)
                                                                   {
                                                                       return size == track.sizes.front();
                                                                   });
    NByteBuilder sizes;
    sizes.AddBe(hasOneSize ? track.sizes.front() : 0U);
    sizes.AddBe(packetCount);
    NByteBuilder shortPlaces;
    NByteBuilder longPlaces;
    shortPlaces.AddBe(groupCount);
    longPlaces.AddBe(groupCount);
    quint64 pos = start;
    for(quint32 index = 0; index < packetCount; index++)
    {
        if(index % PACKETS_IN_GROUP == 0)
        {
            shortPlaces.AddBe(static_cast<quint32>(pos));
            longPlaces.AddBe(pos);
        }
        if(!hasOneSize)
        {
            sizes.AddBe(track.sizes[index]);
        }
        pos += track.sizes[index];
    }
    const bool isLong = pos > std::numeric_limits<quint32>::max();
    const QByteArray tables = MakeFullBox("stsd", ToWord(1) + NMp4Sound::MakeBox(track.codec, ToBytes(sound))) + MakeFullBox("stts", ToBytes(times)) + MakeFullBox("stsc", ToBytes(groups)) + MakeFullBox("stsz", ToBytes(sizes)) + (isLong ? MakeFullBox("co64", ToBytes(longPlaces)) : MakeFullBox("stco", ToBytes(shortPlaces)));
    const QByteArray box = NMp4Sound::MakeBox("stbl", tables);
    return box;
}

}

QByteArray NMp4Sound::MakeBox(const QByteArray& kind, const QByteArray& content)
{
    constexpr quint64 HEAD_SIZE = 8;
    const QByteArray box = ToWord(NPackField::Fit<quint32>(static_cast<quint64>(content.size()) + HEAD_SIZE)) + kind + content;
    return box;
}

void NMp4Sound::Begin(NFileWriter& out)
{
    out.Write(MakeStart());
    out.Write(ToWord(1) + "mdat" + QByteArray(sizeof(quint64), '\0')); // the size comes last
}

void NMp4Sound::Finish(NFileWriter& out, const NTrack& track, const NSoundTags& tags, const QString& cue)
{
    constexpr quint32 LONG_VERSION = 1U << 24;
    constexpr quint32 VISIBLE = 7;
    constexpr quint32 UNKNOWN_LANGUAGE = 0x55C40000;
    const quint64 dataStart = static_cast<quint64>(MakeStart().size());
    NByteBuilder dataSize;
    dataSize.AddBe(out.GetPos() - dataStart);
    out.WriteAt(dataStart + LONG_HEAD_SIZE - sizeof(quint64), dataSize.GetBytes());

    const auto makeLong = [](quint64 value)
    {
        NByteBuilder bytes;
        bytes.AddBe(value);
        const QByteArray number = ToBytes(bytes);
        return number;
    };
    const QByteArray dates(2 * sizeof(quint64), '\0');
    const QByteArray matrix = ToWord(ONE) + QByteArray(12, '\0') + ToWord(ONE) + QByteArray(12, '\0') + ToWord(1U << 30);
    const QByteArray movieHead = MakeFullBox("mvhd", dates + ToWord(track.rate) + makeLong(track.count) + ToWord(ONE) + ToWord(1U << 24) + QByteArray(8, '\0') + matrix + QByteArray(24, '\0') + ToWord(2), LONG_VERSION);
    const QByteArray trackHead = MakeFullBox("tkhd", dates + ToWord(1) + ToWord(0) + makeLong(track.count) + QByteArray(8, '\0') + ToWord(0) + ToWord(1U << 24) + matrix + QByteArray(8, '\0'), LONG_VERSION | VISIBLE);
    const QByteArray edit = track.skipped == 0 ? QByteArray() : MakeBox("edts", MakeFullBox("elst", ToWord(1) + makeLong(track.count) + makeLong(track.skipped) + ToWord(ONE), LONG_VERSION));
    const QByteArray mediaHead = MakeFullBox("mdhd", dates + ToWord(track.rate) + makeLong(track.count + track.skipped) + ToWord(UNKNOWN_LANGUAGE), LONG_VERSION);
    const QByteArray handler = MakeFullBox("hdlr", ToWord(0) + "soun" + QByteArray(13, '\0'));
    const QByteArray place = MakeBox("dinf", MakeFullBox("dref", ToWord(1) + MakeFullBox("url ", {}, 1)));
    const QByteArray info = MakeBox("minf", MakeFullBox("smhd", ToWord(0)) + place + MakeTables(track, dataStart + LONG_HEAD_SIZE));
    const QByteArray texts = MakeTags(tags, cue) + MakeChapters(tags.GetChapters());
    out.Write(MakeBox("moov", movieHead + MakeBox("trak", trackHead + edit + MakeBox("mdia", mediaHead + handler + info)) + (texts.isEmpty() ? QByteArray() : MakeBox("udta", texts))));
}

}
