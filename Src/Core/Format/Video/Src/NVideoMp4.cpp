#include "NVideoParts.h"

#include "NByteParser.h"
#include "NGamePack.h"
#include "NMp4File.h"
#include "NVideoFrames.h"

namespace NoAdZip
{

namespace
{

using NBoxes = std::vector<NMp4File::NBox>;

struct NTrack final
{
    QString name;
    quint32 defaultSize = 0;
};

[[nodiscard]] QString TrackName(const QByteArray& type, const quint32 id, const QByteArray& codec)
{
    QString category = QStringLiteral("data");
    if(type == "vide")
    {
        category = QStringLiteral("video");
    }
    else if(type == "soun")
    {
        category = QStringLiteral("audio");
    }
    else if(type == "text" || type == "sbtl" || type == "subt" || type == "clcp")
    {
        category = QStringLiteral("subtitle");
    }
    QString name = QStringLiteral("%1-%2").arg(category).arg(id);
    if(codec.size() == 4 && std::ranges::all_of(codec, [](const char value)
                                                {
                                                    return (value >= '0' && value <= '9') || (value >= 'A' && value <= 'Z') || (value >= 'a' && value <= 'z');
                                                }))
    {
        name += QLatin1Char('-') + QString::fromLatin1(codec);
    }
    return name;
}

// The bytes in a group of samples of one size.
struct NSampleGroup final
{
    quint32 count = 1;
    quint32 bytes = 0;
};

// Old QuickTime sound gives one byte as the size of a sample. The real one is in the description.
[[nodiscard]] NSampleGroup ReadSoundGroup(const QByteArray& description)
{
    constexpr quint64 VERSION = 24;
    constexpr quint8 BYTE_BITS = 8;
    NSampleGroup group{ 1, 1 };
    const QByteArray codec = description.mid(12, 4);
    NByteParser fields(description);
    fields.Skip(VERSION);
    const quint16 version = fields.ReadBe16();
    fields.Skip(6); // revision and vendor
    const quint32 channels = fields.ReadBe16();
    const quint32 bits = fields.ReadBe16();
    if(version == 1)
    {
        fields.Skip(8); // compression, packet size and rate
        const quint32 count = fields.ReadBe32();
        fields.Skip(4); // bytes in a packet of one channel
        const quint32 bytes = fields.ReadBe32();
        if(count && bytes)
        {
            group = { count, bytes };
        }
    }
    else if(version == 0 && channels && bits >= BYTE_BITS && (codec == "raw " || codec == "twos" || codec == "sowt"))
    {
        group.bytes = channels * (bits / BYTE_BITS);
    }
    return group;
}

// Work in chunks, not individual samples. A PCM track can have billions of samples.
void ReadChunks(const NBoxes& tables, const QString& name, const bool isSound, NVideoParts& parts)
{
    NByteParser sizes(NMp4File::Find(tables, "stsz"));
    if(!sizes.GetLeft())
    {
        ThrowUnsupported(QStringLiteral("MP4 stsz"));
    }
    sizes.Skip(4);
    const quint32 fixed = sizes.ReadBe32();
    quint32 remaining = sizes.ReadBe32();
    if(!remaining)
    {
        return;
    }
    const NSampleGroup group = isSound && fixed == 1 ? ReadSoundGroup(NMp4File::Find(tables, "stsd")) : NSampleGroup{ 1, fixed };
    const QByteArray large = NMp4File::Find(tables, "co64");
    NByteParser offsets(large.isEmpty() ? NMp4File::Find(tables, "stco") : large);
    offsets.Skip(4);
    const quint32 chunks = offsets.ReadBe32();
    NByteParser runs(NMp4File::Find(tables, "stsc"));
    runs.Skip(4);
    quint32 changes = runs.ReadBe32();
    if(!changes || !chunks || runs.ReadBe32() != 1)
    {
        ThrowDamaged();
    }
    quint32 next = 1;
    quint32 samples = 0;
    for(quint64 chunk = 1; chunk <= chunks; chunk++)
    {
        if(chunk == next)
        {
            samples = runs.ReadBe32();
            runs.Skip(4); // sample description
            next = --changes ? runs.ReadBe32() : 0;
            if(changes && next <= chunk)
            {
                ThrowDamaged();
            }
        }
        if(!samples || samples > remaining)
        {
            ThrowDamaged();
        }
        remaining -= samples;
        const quint64 offset = large.isEmpty() ? offsets.ReadBe32() : offsets.ReadBe64();
        quint64 size = quint64{ samples } / group.count * group.bytes;
        if(!fixed)
        {
            for(quint32 sample = 0; sample < samples; sample++)
            {
                size += sizes.ReadBe32();
            }
        }
        parts.Add(name, offset, size);
    }
    if(remaining || changes)
    {
        ThrowDamaged();
    }
}

void ReadFragment(const QByteArray& data, const quint64 start, const QHash<quint32, NTrack>& tracks, NVideoParts& parts)
{
    constexpr quint32 BASE_OFFSET = 0x000001;
    constexpr quint32 DESCRIPTION = 0x000002;
    constexpr quint32 DURATION = 0x000008;
    constexpr quint32 DEFAULT_SIZE = 0x000010;
    constexpr quint32 BASE_IS_MOOF = 0x020000;
    constexpr quint32 DATA_OFFSET = 0x000001;
    constexpr quint32 FIRST_FLAGS = 0x000004;
    constexpr quint32 SAMPLE_DURATION = 0x000100;
    constexpr quint32 SAMPLE_SIZE = 0x000200;
    constexpr quint32 SAMPLE_FLAGS = 0x000400;
    constexpr quint32 COMPOSITION_TIME = 0x000800;
    quint64 pos = start;
    for(const auto& box : NMp4File::ReadBoxes(data))
    {
        if(box.kind != "traf")
        {
            continue;
        }
        const NBoxes entries = NMp4File::ReadBoxes(box.data);
        NByteParser header(NMp4File::Find(entries, "tfhd"));
        const quint32 fields = header.ReadBe32();
        const quint32 id = header.ReadBe32();
        const auto track = tracks.constFind(id);
        if(track == tracks.cend())
        {
            ThrowDamaged();
        }
        const quint64 base = fields & BASE_OFFSET ? header.ReadBe64() : (fields & BASE_IS_MOOF ? start : pos);
        pos = base;
        header.Skip((fields & DESCRIPTION ? 4 : 0) + (fields & DURATION ? 4 : 0));
        const quint32 fixed = fields & DEFAULT_SIZE ? header.ReadBe32() : track->defaultSize;
        for(const auto& run : entries)
        {
            if(run.kind != "trun")
            {
                continue;
            }
            NByteParser table(run.data);
            const quint32 flags = table.ReadBe32();
            const quint32 count = table.ReadBe32();
            if(flags & DATA_OFFSET)
            {
                const qint64 delta = static_cast<qint32>(table.ReadBe32());
                if(base > std::numeric_limits<qint64>::max() || (delta < 0 && base < static_cast<quint64>(-delta)))
                {
                    ThrowDamaged();
                }
                pos = base + delta;
            }
            table.Skip(flags & FIRST_FLAGS ? 4 : 0);
            const quint32 before = flags & SAMPLE_DURATION ? 4 : 0;
            const quint32 after = (flags & SAMPLE_FLAGS ? 4 : 0) + (flags & COMPOSITION_TIME ? 4 : 0);
            quint64 size = 0;
            if(flags & SAMPLE_SIZE)
            {
                for(quint32 index = 0; index < count; index++)
                {
                    table.Skip(before);
                    size += table.ReadBe32();
                    table.Skip(after);
                }
            }
            else
            {
                table.Skip(quint64{ count } * (before + after));
                size = quint64{ count } * fixed;
            }
            parts.Add(track->name, pos, size);
            pos += size;
        }
    }
}

// Image sequences made by this application have one constant-rate chunk.
[[nodiscard]] NArchiveReaderPtr OpenImages(const NFileReaderPtr& file, const NBoxes& media, const NBoxes& tables, const bool isJpeg)
{
    NByteParser clock(NMp4File::Find(media, "mdhd"));
    clock.Skip(12);
    const quint32 rate = clock.ReadBe32();
    NByteParser times(NMp4File::Find(tables, "stts"));
    times.Skip(4);
    if(times.ReadBe32() != 1)
    {
        return nullptr;
    }
    const quint32 count = times.ReadBe32();
    const quint32 scale = times.ReadBe32();
    NByteParser offsets(NMp4File::Find(tables, "stco"));
    offsets.Skip(4);
    if(offsets.ReadBe32() != 1)
    {
        return nullptr;
    }
    quint64 pos = offsets.ReadBe32();
    NByteParser sizes(NMp4File::Find(tables, "stsz"));
    sizes.Skip(4);
    if(!rate || !scale || !count || count > NVideoFrames::MAX_FRAMES || sizes.ReadBe32() || sizes.ReadBe32() != count)
    {
        ThrowDamaged();
    }
    NGamePack::CheckCount(count, sizeof(quint32), sizes.GetLeft());
    auto reader = std::make_unique<NPackedReader>();
    NGamePack::AddText(*reader, NVideoFrames::TIMING, QByteArray::number(rate) + '/' + QByteArray::number(scale) + '\n');
    const QString extension = isJpeg ? QStringLiteral(".jpg") : QStringLiteral(".png");
    for(quint32 index = 1; index <= count; index++)
    {
        const quint32 size = sizes.ReadBe32();
        if(!size || size > NVideoFrames::MAX_FRAME_BYTES)
        {
            ThrowDamaged();
        }
        const QString name = QStringLiteral("frame%1").arg(index, 7, 10, QLatin1Char('0')) + extension;
        NGamePack::AddStored(*reader, file, name, { pos, size });
        pos += size;
    }
    return reader;
}

}

NArchiveReaderPtr NVideoParts::ReadMp4()
{
    constexpr quint64 BOX_HEADER = 8;
    constexpr quint64 MAX_TABLE = 128ULL * 1024 * 1024;
    QHash<quint32, NTrack> tracks;
    std::vector<NExtent> mediaData;
    bool hasVideo = false;
    NArchiveReaderPtr images;
    quint64 pos = 0;
    while(pos < this->file->GetSize())
    {
        const quint64 left = this->file->GetSize() - pos;
        NByteParser header(this->file->Peek(pos, 16));
        quint64 size = header.ReadBe32();
        const QByteArray type = header.ReadBytes(4);
        if(size == 1)
        {
            size = header.ReadBe64();
        }
        const quint64 head = header.GetPos();
        size = size ? size : left;
        if(size < head || size > left)
        {
            ThrowDamaged();
        }
        if(type == "mdat")
        {
            mediaData.push_back({ pos + head, size - head });
        }
        else if(type == "moov" || type == "moof")
        {
            if(size > MAX_TABLE)
            {
                throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
            }
            const QByteArray data = this->file->ReadBlock(pos + head, size - head);
            if(type == "moof")
            {
                ReadFragment(data, pos, tracks, *this);
                pos += size;
                continue;
            }
            const NBoxes movie = NMp4File::ReadBoxes(data);
            const bool isSingle = std::ranges::count(movie, "trak", &NMp4File::NBox::kind) == 1;
            for(const auto& box : movie)
            {
                if(box.kind != "trak")
                {
                    continue;
                }
                const NBoxes track = NMp4File::ReadBoxes(box.data);
                NByteParser info(NMp4File::Find(track, "tkhd"));
                const bool isLong = info.ReadU8() == 1;
                info.Skip(3 + (isLong ? 16 : 8));
                const quint32 id = info.ReadBe32();
                const NBoxes media = NMp4File::ReadBoxes(NMp4File::Find(track, "mdia"));
                const QByteArray kind = NMp4File::Find(media, "hdlr").mid(8, 4);
                const NBoxes details = NMp4File::ReadBoxes(NMp4File::Find(media, "minf"));
                const NBoxes tables = NMp4File::ReadBoxes(NMp4File::Find(details, "stbl"));
                const QByteArray description = NMp4File::Find(tables, "stsd");
                const QByteArray codec = description.mid(BOX_HEADER + 4, 4);
                if(!id || tracks.contains(id))
                {
                    ThrowDamaged();
                }
                hasVideo = hasVideo || kind == "vide";
                constexpr qsizetype VENDOR_OFFSET = 28;
                if(isSingle && kind == "vide" && (codec == "jpeg" || codec == "png ") && description.mid(VENDOR_OFFSET, 4) == "NAZP")
                {
                    images = OpenImages(this->file, media, tables, codec == "jpeg");
                }
                QString name = TrackName(kind, id, codec);
                const bool isHevc = codec == "hvc1" || codec == "hev1";
                if(kind == "vide" && (isHevc || codec == "avc1" || codec == "avc3"))
                {
                    constexpr qsizetype VISUAL_FIELDS = 78;
                    const NBoxes fields = NMp4File::ReadBoxes(description.mid(2 * BOX_HEADER + VISUAL_FIELDS));
                    const QString path = name + (isHevc ? QStringLiteral(".h265") : QStringLiteral(".h264"));
                    SetNalConfig(path, NMp4File::Find(fields, isHevc ? "hvcC" : "avcC"), isHevc);
                    if(this->configs.contains(path))
                    {
                        name = path;
                    }
                }
                tracks.insert(id, { name, 0 });
                ReadChunks(tables, name, kind == "soun", *this);
            }
            for(const auto& item : NMp4File::ReadBoxes(NMp4File::Find(movie, "mvex")))
            {
                if(item.kind == "trex")
                {
                    NByteParser defaults(item.data);
                    defaults.Skip(4);
                    const quint32 id = defaults.ReadBe32();
                    defaults.Skip(8);
                    if(tracks.contains(id))
                    {
                        tracks[id].defaultSize = defaults.ReadBe32();
                    }
                }
            }
        }
        pos += size;
    }
    if(!hasVideo)
    {
        ThrowUnsupported(QStringLiteral("MP4 video"));
    }
    // A chunk may not refer to metadata or to a different file.
    for(const NPart& part : this->parts)
    {
        const auto after = std::ranges::upper_bound(mediaData, part.offset, {}, &NExtent::offset);
        if(after == mediaData.begin())
        {
            ThrowDamaged();
        }
        const NExtent& payload = *(after - 1);
        if(part.offset + part.size > payload.offset + payload.size)
        {
            ThrowDamaged();
        }
    }
    return images;
}

}
