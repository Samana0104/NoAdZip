#include "NVideoParts.h"

#include <QtEndian>

#include "NByteBuilder.h"
#include "NFileSource.h"
#include "NGamePack.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView SLOT{ "videoParts" };
constexpr QLatin1StringView MAP_NAME{ "layout.nazv" };
constexpr QByteArrayView MAGIC{ "NAZVIDEO1" };
constexpr quint64 MAX_CONFIG = 1024 * 1024;
constexpr quint8 NAL_FLAG = 0x80;
constexpr size_t LENGTH_SIZE = sizeof(quint32);
constexpr std::array<quint8, LENGTH_SIZE> START_CODE{ 0, 0, 0, 1 };

// AVC and HEVC use four-byte sizes in most movies. Annex B uses start codes instead.
class NAnnexSource final : public NByteSource
{
public:
    NAnnexSource(const NFileReaderPtr& file, const std::vector<NExtent>& extents, QByteArray config)
        : source(file, extents)
        , config(std::move(config))
    {
    }

    [[nodiscard]] size_t Read(quint8* out, const size_t size) override
    {
        size_t done = 0;
        while(done < size)
        {
            if(this->pos < this->config.size())
            {
                const size_t step = std::min(size - done, static_cast<size_t>(this->config.size() - this->pos));
                std::memcpy(out + done, this->config.constData() + this->pos, step);
                done += step;
                this->pos += step;
            }
            else if(this->marker < LENGTH_SIZE)
            {
                out[done++] = START_CODE[this->marker++];
            }
            else if(this->left)
            {
                const size_t step = std::min<size_t>(this->left, size - done);
                this->source.ReadExact(out + done, step);
                this->left -= step;
                done += step;
            }
            else
            {
                std::array<quint8, LENGTH_SIZE> bytes{};
                const size_t count = this->source.ReadFully(bytes.data(), bytes.size());
                if(!count)
                {
                    break;
                }
                if(count != LENGTH_SIZE)
                {
                    ThrowDamaged();
                }
                this->left = qFromBigEndian<quint32>(bytes.data());
                this->marker = 0;
            }
        }
        return done;
    }

private:
    NFileSource source;
    QByteArray config;
    qsizetype pos = 0;
    size_t marker = LENGTH_SIZE;
    quint32 left = 0;
};

constexpr size_t MAX_TRACKS = 128;
constexpr size_t MAX_PARTS = 4'000'000;
constexpr quint64 MAX_MAP = 80ULL * 1024 * 1024;

const std::map<NVideoKind, QStringList> SUFFIXES{
    { NVideoKind::AVI, { QStringLiteral("avi") } },
    { NVideoKind::MP4, { QStringLiteral("mp4"), QStringLiteral("mov"), QStringLiteral("m4v"), QStringLiteral("3gp"), QStringLiteral("3g2"), QStringLiteral("f4v"), QStringLiteral("qt") } },
    { NVideoKind::MATROSKA, { QStringLiteral("mkv"), QStringLiteral("webm"), QStringLiteral("mk3d") } },
    { NVideoKind::TRANSPORT, { QStringLiteral("ts"), QStringLiteral("mts"), QStringLiteral("m2ts"), QStringLiteral("m2t") } },
    { NVideoKind::PROGRAM, { QStringLiteral("mpg"), QStringLiteral("mpeg"), QStringLiteral("vob"), QStringLiteral("mod"), QStringLiteral("ps") } },
    { NVideoKind::FLASH, { QStringLiteral("flv") } },
    { NVideoKind::OGG, { QStringLiteral("ogv"), QStringLiteral("ogm") } },
    { NVideoKind::ASF, { QStringLiteral("wmv"), QStringLiteral("asf") } },
    { NVideoKind::MXF, { QStringLiteral("mxf") } },
    { NVideoKind::IVF, { QStringLiteral("ivf") } },
    { NVideoKind::AVC, { QStringLiteral("h264"), QStringLiteral("264"), QStringLiteral("avc") } },
    { NVideoKind::HEVC, { QStringLiteral("h265"), QStringLiteral("265"), QStringLiteral("hevc") } },
    { NVideoKind::VVC, { QStringLiteral("h266"), QStringLiteral("266"), QStringLiteral("vvc") } },
    { NVideoKind::MPEG, { QStringLiteral("m1v"), QStringLiteral("m2v"), QStringLiteral("mpv"), QStringLiteral("mpeg"), QStringLiteral("mpg") } },
    { NVideoKind::MPEG4, { QStringLiteral("m4v") } },
    { NVideoKind::AV1, { QStringLiteral("obu"), QStringLiteral("av1") } }
};

}

QStringList NVideoParts::GetSuffixes(const NVideoKind family)
{
    QStringList result;
    for(const auto& [kind, suffixes] : SUFFIXES)
    {
        if(family == NVideoKind::UNKNOWN ? kind != NVideoKind::AVI : kind == family)
        {
            result << suffixes;
        }
    }
    result.removeDuplicates();
    return result;
}

NPackSlot NVideoParts::GetSlot(const bool isRequired)
{
    return { SLOT, NSlotKind::FILES, { MAP_NAME, QStringLiteral("*.bin"), QStringLiteral("*.h264"), QStringLiteral("*.h265"), QStringLiteral("*.ogg") }, isRequired, {}, {} };
}

bool NVideoParts::HasParts(const NPackJob& job)
{
    return job.FindFile(SLOT) != nullptr;
}

NVideoParts::NVideoParts(NFileReaderPtr file)
    : file(std::move(file))
    , names{ QStringLiteral("container.bin") }
{
}

void NVideoParts::SetNalConfig(const QString& name, const QByteArray& data, const bool isHevc)
{
    constexpr quint64 HEVC_FIELDS = 21;
    constexpr quint64 AVC_FIELDS = 4;
    constexpr quint8 SIZE_MASK = 3;
    constexpr quint8 SPS_MASK = 0x1F;
    if(data.isEmpty() || data[0] != 1 || static_cast<quint64>(data.size()) > MAX_CONFIG)
    {
        return;
    }
    NByteParser parser(data);
    parser.Skip(isHevc ? HEVC_FIELDS : AVC_FIELDS);
    if((parser.ReadU8() & SIZE_MASK) + 1 != LENGTH_SIZE)
    {
        return;
    }
    QByteArray config;
    const quint8 groups = isHevc ? parser.ReadU8() : 2;
    for(quint8 group = 0; group < groups; group++)
    {
        quint16 count = 0;
        if(isHevc)
        {
            parser.Skip(1);
            count = parser.ReadBe16();
        }
        else
        {
            count = parser.ReadU8() & (group ? 0xFF : SPS_MASK);
        }
        for(quint16 index = 0; index < count; index++)
        {
            const quint16 length = parser.ReadBe16();
            if(!length || static_cast<quint64>(config.size()) + LENGTH_SIZE + length > MAX_CONFIG)
            {
                ThrowDamaged();
            }
            config.append(reinterpret_cast<const char*>(START_CODE.data()), LENGTH_SIZE);
            config += parser.ReadBytes(length);
        }
    }
    if(!config.isEmpty())
    {
        if(this->configs.size() >= static_cast<qsizetype>(MAX_TRACKS))
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        this->configs.insert(name, config);
    }
}

// Samples that are not made of sized units stay as they are, such as blocks without their first bytes.
void NVideoParts::DropBadConfigs()
{
    for(const NPart& part : this->parts)
    {
        QString& name = this->names[part.track];
        if(!this->configs.contains(name))
        {
            continue;
        }
        quint64 left = part.size;
        while(left >= LENGTH_SIZE)
        {
            const QByteArray length = this->file->ReadBlock(part.offset + part.size - left, LENGTH_SIZE);
            const quint64 bytes = LENGTH_SIZE + quint64{ qFromBigEndian<quint32>(length.constData()) };
            if(bytes > left)
            {
                break;
            }
            left -= bytes;
        }
        if(left)
        {
            this->configs.remove(name);
            name += QStringLiteral(".bin");
        }
    }
}

void NVideoParts::Add(const QString& name, const quint64 offset, const quint64 size)
{
    if(!size)
    {
        return;
    }
    if(offset > this->file->GetSize() || size > this->file->GetSize() - offset)
    {
        ThrowDamaged();
    }
    if(!this->ids.contains(name))
    {
        if(this->names.size() >= static_cast<qsizetype>(MAX_TRACKS))
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        this->ids.insert(name, static_cast<quint8>(this->names.size()));
        const bool isNal = this->configs.contains(name);
        const bool isOgg = name.startsWith(QLatin1StringView("ogg-"));
        this->names << (isNal ? name : name + (isOgg ? QStringLiteral(".ogg") : QStringLiteral(".bin")));
    }
    const quint8 track = this->ids.value(name);
    if(!this->parts.empty())
    {
        NPart& last = this->parts.back();
        if(last.track == track && last.offset + last.size == offset)
        {
            last.size += size;
            return;
        }
    }
    if(this->parts.size() >= MAX_PARTS)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    this->parts.push_back({ offset, size, track });
}

NArchiveReaderPtr NVideoParts::Finish(const NVideoKind kind)
{
    if(this->parts.empty())
    {
        ThrowDamaged();
    }
    std::ranges::sort(this->parts, {}, &NPart::offset);
    DropBadConfigs();
    const size_t count = static_cast<size_t>(this->names.size());
    std::vector<std::vector<NExtent>> tracks(count);
    std::vector<quint64> sizes(count);
    NByteBuilder map;
    map.AddBytes(MAGIC.toByteArray());
    map.AddU8(static_cast<quint8>(kind));
    map.AddU8(static_cast<quint8>(count));
    for(const QString& name : this->names)
    {
        const QByteArray text = name.toUtf8();
        if(text.size() > std::numeric_limits<quint8>::max())
        {
            ThrowDamaged();
        }
        map.AddU8(static_cast<quint8>(text.size()));
        map.AddBytes(text);
        const QByteArray config = this->configs.value(name);
        map.AddLe<quint32>(static_cast<quint32>(config.size()));
        map.AddBytes(config);
    }
    quint64 pos = 0;
    const auto emitPart = [&](const quint8 id, const quint64 size)
    {
        if(size)
        {
            tracks[id].push_back({ pos, size });
            sizes[id] += size;
            if(!this->configs.contains(this->names.at(id)))
            {
                map.AddU8(id);
                map.AddLe(size);
            }
            else
            {
                quint64 offset = pos;
                while(offset < pos + size)
                {
                    if(pos + size - offset < LENGTH_SIZE)
                    {
                        ThrowDamaged();
                    }
                    const QByteArray length = this->file->ReadBlock(offset, LENGTH_SIZE);
                    const quint64 bytes = LENGTH_SIZE + quint64{ qFromBigEndian<quint32>(length.constData()) };
                    if(bytes > pos + size - offset)
                    {
                        ThrowDamaged();
                    }
                    map.AddU8(id | NAL_FLAG);
                    map.AddLe(bytes);
                    offset += bytes;
                    if(map.GetBytes().size() > MAX_MAP)
                    {
                        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
                    }
                }
            }
            pos += size;
        }
    };
    for(const NPart& part : this->parts)
    {
        if(part.offset < pos)
        {
            ThrowDamaged();
        }
        emitPart(0, part.offset - pos);
        emitPart(part.track, part.size);
    }
    emitPart(0, this->file->GetSize() - pos);
    auto reader = std::make_unique<NPackedReader>();
    const auto& bytes = map.GetBytes();
    if(bytes.size() > MAX_MAP)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    NGamePack::AddText(*reader, MAP_NAME, QByteArray(reinterpret_cast<const char*>(bytes.data()), static_cast<qsizetype>(bytes.size())));
    for(size_t id = 0; id < count; id++)
    {
        NArchiveEntry entry;
        entry.path = this->names.at(static_cast<qsizetype>(id));
        const QByteArray config = this->configs.value(entry.path);
        sizes[id] += config.size();
        entry.size = static_cast<qint64>(sizes[id]);
        reader->AddFile(std::move(entry), sizes[id], std::nullopt, [source = this->file, extents = std::move(tracks[id]), config]
                        {
                            NSourcePtr stream;
                            if(config.isEmpty())
                            {
                                stream = std::make_unique<NFileSource>(source, extents);
                            }
                            else
                            {
                                stream = std::make_unique<NAnnexSource>(source, extents, config);
                            }
                            return stream;
                        });
    }
    return reader;
}

void NVideoParts::Restore(const NPackJob& job, const NPackInput& input, NByteSink& out)
{
    const QList<NPackItem> items = job.GetFiles(SLOT);
    QHash<QString, const NPackItem*> files;
    for(const NPackItem& item : items)
    {
        const QString name = item.path.section(QLatin1Char('/'), -1);
        if(files.contains(name))
        {
            ThrowUnsupported(item.path);
        }
        files.insert(name, &item);
    }
    const NPackItem* layout = files.take(MAP_NAME);
    if(!layout)
    {
        ThrowUnsupported(MAP_NAME);
    }
    NByteParser map(input.Read(*layout, MAX_MAP));
    if(map.ReadBytes(MAGIC.size()) != MAGIC)
    {
        ThrowDamaged();
    }
    const auto kind = static_cast<NVideoKind>(map.ReadU8());
    const auto family = SUFFIXES.find(kind);
    if(family == SUFFIXES.end() || !family->second.contains(job.suffix))
    {
        ThrowUnsupported(job.suffix);
    }
    const quint8 count = map.ReadU8();
    if(count < 2 || count > MAX_TRACKS || files.size() != count)
    {
        ThrowDamaged();
    }
    // Only use the supplied items. Never open a path from an untrusted layout.
    std::vector<NSourcePtr> sources;
    std::vector<quint64> left;
    std::array<bool, MAX_TRACKS> isNal{};
    for(quint8 index = 0; index < count; index++)
    {
        const QString name = QString::fromUtf8(map.ReadBytes(map.ReadU8()));
        const NPackItem* item = files.take(name);
        if(!item || (index && !item->size))
        {
            ThrowDamaged();
        }
        sources.push_back(input.Open(*item));
        const quint32 configSize = map.ReadLe32();
        if(configSize > MAX_CONFIG || configSize > item->size)
        {
            ThrowDamaged();
        }
        if(configSize)
        {
            isNal[index] = true;
            QByteArray config(configSize, Qt::Uninitialized);
            sources.back()->ReadExact(reinterpret_cast<quint8*>(config.data()), configSize);
            if(config != map.ReadBytes(configSize))
            {
                ThrowDamaged();
            }
            input.GetMonitor().Advance(configSize);
        }
        left.push_back(item->size - configSize);
    }
    constexpr size_t BUFFER_SIZE = 256 * 1024;
    std::vector<quint8> buffer(BUFFER_SIZE);
    while(map.GetLeft())
    {
        const quint8 record = map.ReadU8();
        const quint8 id = record & ~NAL_FLAG;
        quint64 size = map.ReadLe64();
        if(id >= count || !size || size > left[id])
        {
            ThrowDamaged();
        }
        left[id] -= size;
        if(isNal[id] != static_cast<bool>(record & NAL_FLAG))
        {
            ThrowDamaged();
        }
        if(isNal[id])
        {
            if(size < LENGTH_SIZE || size - LENGTH_SIZE > std::numeric_limits<quint32>::max())
            {
                ThrowDamaged();
            }
            std::array<quint8, LENGTH_SIZE> marker{};
            sources[id]->ReadExact(marker.data(), marker.size());
            if(marker != START_CODE)
            {
                ThrowDamaged();
            }
            size -= LENGTH_SIZE;
            qToBigEndian<quint32>(static_cast<quint32>(size), marker.data());
            out.Write(marker);
            input.GetMonitor().Advance(LENGTH_SIZE);
        }
        while(size)
        {
            const size_t step = static_cast<size_t>(std::min<quint64>(buffer.size(), size));
            sources[id]->ReadExact(buffer.data(), step);
            out.Write(buffer.data(), step);
            input.GetMonitor().Advance(step);
            size -= step;
        }
    }
    if(std::ranges::max(left) != 0)
    {
        ThrowDamaged();
    }
}

}
