#include "NMp4Format.h"

#include <QHash>

#include "NAacSound.h"
#include "NAlacSound.h"
#include "NByteParser.h"
#include "NFileSource.h"
#include "NFlacDecoder.h"
#include "NFlacFormat.h"
#include "NMp4File.h"
#include "NMpegFormat.h"

namespace NoAdZip
{

namespace
{

using NTrack = NMp4File::NTrack;

// The texts and pictures of iTunes
void ReadTags(const QByteArray& userData, NSoundTags& tags)
{
    // The first letter of most names is a copyright sign.
    static const QHash<QByteArray, QString> NAMES{
        { "\251nam", QStringLiteral("TITLE") },
        { "\251ART", QStringLiteral("ARTIST") },
        { "\251alb", QStringLiteral("ALBUM") },
        { "aART", QStringLiteral("ALBUMARTIST") },
        { "\251day", QStringLiteral("DATE") },
        { "\251gen", QStringLiteral("GENRE") },
        { "\251wrt", QStringLiteral("COMPOSER") },
        { "\251cmt", QStringLiteral("COMMENT") },
        { "\251lyr", QStringLiteral("LYRICS") },
        { "\251too", QStringLiteral("ENCODER") },
        { "\251grp", QStringLiteral("GROUPING") },
        { "cprt", QStringLiteral("COPYRIGHT") },
        { "desc", QStringLiteral("DESCRIPTION") }
    };
    constexpr qsizetype FLAGS_SIZE = 4;
    constexpr qsizetype DATA_HEAD_SIZE = 8;
    constexpr quint32 FRONT = 3;
    const QByteArray meta = NMp4File::Find(NMp4File::ReadBoxes(userData), "meta");
    for(const NMp4File::NBox& item : NMp4File::ReadBoxes(NMp4File::Find(NMp4File::ReadBoxes(meta.mid(FLAGS_SIZE)), "ilst")))
    {
        const std::vector<NMp4File::NBox> parts = NMp4File::ReadBoxes(item.data);
        for(const NMp4File::NBox& part : parts)
        {
            const QByteArray value = part.data.mid(DATA_HEAD_SIZE);
            if(part.kind != "data")
            {
                continue;
            }
            if(item.kind == "covr")
            {
                tags.AddPicture(value, FRONT);
            }
            else if((item.kind == "trkn" || item.kind == "disk") && value.size() >= 6)
            {
                NByteParser numbers(value);
                numbers.Skip(2);
                const quint16 number = numbers.ReadBe16();
                const quint16 total = numbers.ReadBe16();
                const QString text = total == 0 ? QString::number(number) : QStringLiteral("%1/%2").arg(number).arg(total);
                tags.Add(item.kind == "trkn" ? QStringLiteral("TRACKNUMBER") : QStringLiteral("DISCNUMBER"), number == 0 ? QString() : text);
            }
            else if(item.kind == "----")
            {
                const QString name = QString::fromUtf8(NMp4File::Find(parts, "name").mid(FLAGS_SIZE));
                if(!name.startsWith(QLatin1StringView("iTun"))) // numbers for the player
                {
                    tags.Add(name, QString::fromUtf8(value));
                }
            }
            else if(NAMES.contains(item.kind))
            {
                tags.Add(NAMES.value(item.kind), QString::fromUtf8(value));
            }
        }
    }

    // Chapters of audio books, in the form of Nero
    const QByteArray list = NMp4File::Find(NMp4File::ReadBoxes(userData), "chpl");
    if(!list.isEmpty())
    {
        constexpr double UNITS = 1e7; // in a second
        NByteParser chapters(list);
        const bool isNew = chapters.ReadU8() != 0;
        chapters.Skip(FLAGS_SIZE - 1 + (isNew ? sizeof(quint32) : 0));
        for(quint8 left = chapters.ReadU8(); left > 0 && chapters.GetLeft() > sizeof(quint64); left--)
        {
            const double seconds = static_cast<double>(chapters.ReadBe64()) / UNITS;
            tags.AddChapter(seconds, QString::fromUtf8(chapters.ReadBytes(chapters.ReadU8())));
        }
    }
}

// Chapters in a track of texts
void ReadChapters(const NFileReader& file, const NTrack& track, NSoundTags& tags)
{
    constexpr quint64 MAX_TEXT_SIZE = 64 * 1024;
    size_t index = 0;
    double seconds = 0;
    for(const auto& [count, duration] : track.times)
    {
        for(quint32 repeat = 0; repeat < count && index < track.samples.size(); repeat++)
        {
            const NExtent& sample = track.samples[index++];
            NByteParser parser(file.ReadBlock(sample.offset, std::min(sample.size, MAX_TEXT_SIZE)));
            const QByteArray text = parser.ReadBytes(std::min<quint64>(parser.ReadBe16(), parser.GetLeft()));
            tags.AddChapter(seconds, QString::fromUtf8(text));
            seconds += static_cast<double>(duration) / track.timeScale;
        }
    }
}

[[nodiscard]] NSound OpenAlac(const NFileReaderPtr& file, const NTrack& track)
{
    const QByteArray stored = NMp4File::Find(NMp4File::ReadBoxes(track.setup), "alac");
    const QByteArray wrapped = NMp4File::Find(NMp4File::ReadBoxes(track.setup), "wave");
    const NAlacBlock::NConfig config = NAlacBlock::ReadConfig(stored.isEmpty() ? NMp4File::Find(NMp4File::ReadBoxes(wrapped), "alac").mid(4) : stored.mid(4));
    std::vector<quint32> counts;
    for(const auto& [count, duration] : track.times)
    {
        const size_t added = std::min<size_t>(count, track.samples.size() - counts.size());
        counts.insert(counts.end(), added, std::min(duration, config.frameCount));
    }
    std::vector<NExtent> packets = track.samples;
    packets.resize(counts.size());
    const NSound sound = NAlacSound::Make(file, config, track.rate, std::move(counts), std::move(packets));
    return sound;
}

// Finds the setup of the codec, which is a list of parts in a form of its own.
[[nodiscard]] QByteArray FindSetup(const NTrack& track)
{
    constexpr quint8 STREAM = 3;
    constexpr quint8 DECODER = 4;
    constexpr quint8 SETUP = 5;
    constexpr quint8 MORE_FLAG = 0x80;
    const std::vector<NMp4File::NBox> boxes = NMp4File::ReadBoxes(track.setup);
    const QByteArray stored = NMp4File::Find(boxes, "esds");
    NByteParser parser((stored.isEmpty() ? NMp4File::Find(NMp4File::ReadBoxes(NMp4File::Find(boxes, "wave")), "esds") : stored).mid(4));
    while(parser.GetLeft() > 2)
    {
        const quint8 kind = parser.ReadU8();
        quint32 size = 0;
        quint8 part = MORE_FLAG;
        while((part & MORE_FLAG) != 0)
        {
            part = parser.ReadU8();
            size = size << 7 | (part & ~MORE_FLAG);
        }
        if(kind == SETUP)
        {
            const QByteArray bytes = parser.ReadBytes(std::min<quint64>(size, parser.GetLeft()));
            return bytes;
        }
        if(kind == STREAM)
        {
            constexpr quint8 LINKED = 0x80;
            constexpr quint8 NAMED = 0x40;
            constexpr quint8 TIMED = 0x20;
            parser.Skip(2);
            const quint8 flags = parser.ReadU8();
            parser.Skip((flags & LINKED) != 0 ? 2 : 0);
            parser.Skip((flags & NAMED) != 0 ? parser.ReadU8() : 0);
            parser.Skip((flags & TIMED) != 0 ? 2 : 0);
        }
        else
        {
            constexpr quint32 DECODER_SIZE = 13;
            parser.Skip(kind == DECODER ? DECODER_SIZE : size);
        }
    }
    return QByteArray();
}

// What iTunes says about the samples that are not a part of the sound
[[nodiscard]] std::optional<NAacSound::NRange> FindRange(const QByteArray& userData)
{
    const QByteArray meta = NMp4File::Find(NMp4File::ReadBoxes(userData), "meta");
    for(const NMp4File::NBox& item : NMp4File::ReadBoxes(NMp4File::Find(NMp4File::ReadBoxes(meta.mid(4)), "ilst")))
    {
        const std::vector<NMp4File::NBox> parts = NMp4File::ReadBoxes(item.data);
        if(item.kind == "----" && NMp4File::Find(parts, "name").mid(4) == "iTunSMPB")
        {
            constexpr qsizetype SKIP_PLACE = 1;
            constexpr qsizetype COUNT_PLACE = 3;
            constexpr int HEXADECIMAL = 16;
            const QList<QByteArray> numbers = NMp4File::Find(parts, "data").mid(8).simplified().split(' ');
            NAacSound::NRange range;
            range.skip = numbers.value(SKIP_PLACE).toULongLong(nullptr, HEXADECIMAL);
            const quint64 count = numbers.value(COUNT_PLACE).toULongLong(nullptr, HEXADECIMAL);
            range.count = count == 0 ? std::nullopt : std::optional(count);
            return range;
        }
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<NSound> OpenAac(const NFileReaderPtr& file, const NTrack& track, const QByteArray& userData)
{
    const QByteArray setup = FindSetup(track);
    if(setup.isEmpty())
    {
        // MP3 can be here too. It says everything about itself.
        const NFileReaderPtr stream = std::make_shared<NFileReader>(file, track.samples);
        const NMpegFormat format;
        std::optional<NSound> mpeg = !track.samples.empty() && format.IsMatch(*stream) ? format.ReadContent(stream).sound : std::nullopt;
        return mpeg;
    }
    NAacSound::NRange range{ track.timeScale, track.skip, track.length };
    if(track.skip == 0)
    {
        range = FindRange(userData).value_or(range);
    }
    NSound sound = NAacSound::Make(file, NAacSetup::Read({ reinterpret_cast<const quint8*>(setup.constData()), static_cast<size_t>(setup.size()) }), track.samples, range);
    return sound;
}

[[nodiscard]] std::optional<NSound> OpenFlac(const NFileReaderPtr& file, const NTrack& track, NAudioContent& content)
{
    constexpr quint8 LAST_FLAG = 0x80;
    NByteParser parser(NMp4File::Find(NMp4File::ReadBoxes(track.setup), "dfLa"));
    parser.Skip(4);
    NFlacFormat::NInfo info;
    bool isLast = false;
    while(!isLast)
    {
        const quint32 head = parser.ReadBe32();
        isLast = (head >> 24 & LAST_FLAG) != 0;
        NFlacFormat::ReadBlock(static_cast<quint8>(head >> 24) & ~LAST_FLAG, parser.ReadBytes(head & 0xFFFFFF), info, content);
    }
    return NSound{ info.format, info.count, [file, info, packets = track.samples]
                   {
                       NSourcePtr source = std::make_unique<NFlacDecoder>(std::make_unique<NFileSource>(file, packets), info.format, info.count);
                       return source;
                   },
                   0,
                   {},
                   {} };
}

}

QStringList NMp4Format::GetSuffixes() const
{
    return { QStringLiteral("m4a"), QStringLiteral("m4b"), QStringLiteral("m4r") };
}

bool NMp4Format::IsMatch(const NFileReader& file) const
{
    if(file.Peek(0, 8).mid(4) != "ftyp")
    {
        return false;
    }
    bool isMatch = false;
    try
    {
        const std::vector<NTrack> tracks = NMp4File(file).GetTracks();
        isMatch = std::ranges::find(tracks, "soun", &NTrack::kind) != tracks.end() && std::ranges::find(tracks, "vide", &NTrack::kind) == tracks.end();
    }
    catch(const NArchiveError& error)
    {
        isMatch = error.GetKind() == NArchiveErrorKind::UNSUPPORTED;
    }
    return isMatch;
}

NAudioContent NMp4Format::ReadContent(const NFileReaderPtr& file) const
{
    const NMp4File container(*file);
    const std::vector<NTrack>& tracks = container.GetTracks();
    NAudioContent content;
    ReadTags(container.GetUserData(), content.tags);
    const auto track = std::ranges::find(tracks, "soun", &NTrack::kind);
    if(track == tracks.end())
    {
        return content;
    }
    const auto chapters = std::ranges::find_if(tracks, [&track](const NTrack& candidate)
                                               {
                                                   return candidate.kind == "text" && std::ranges::find(track->chapters, candidate.number) != track->chapters.end();
                                               });
    if(chapters != tracks.end() && content.tags.GetChapters().empty())
    {
        ReadChapters(*file, *chapters, content.tags);
    }
    content.codec = QString::fromLatin1(track->codec);
    if(track->codec == "alac")
    {
        content.sound = OpenAlac(file, *track);
    }
    else if(track->codec == "mp4a")
    {
        content.sound = OpenAac(file, *track, container.GetUserData());
    }
    else if(track->codec == "fLaC")
    {
        content.sound = OpenFlac(file, *track, content);
    }
    return content;
}

}
