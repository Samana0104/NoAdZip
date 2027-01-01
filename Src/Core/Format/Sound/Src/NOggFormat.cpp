#include "NOggFormat.h"

#include "NFileSource.h"
#include "NFlacDecoder.h"
#include "NFlacFormat.h"
#include "NJoinedSource.h"
#include "NOggFile.h"
#include "NOpusDecoder.h"
#include "NPacketSound.h"
#include "NVorbisDecoder.h"

namespace NoAdZip
{

namespace
{

using NStream = NOggFile::NStream;
using NStreamPtr = std::shared_ptr<const NStream>;

// The names that the first packets start with
struct NOggCodec
{
    QByteArray start;
    QByteArray name;
    QByteArray tagStart; // of the packet with the texts
};

[[nodiscard]] const NOggCodec* FindCodec(const QByteArray& packet)
{
    static const std::array CODECS{ NOggCodec{ "\x7F"
                                               "FLAC",
                                               "FLAC", "" },
                                    NOggCodec{ "fLaC", "FLAC", "" }, NOggCodec{ "\x01vorbis", "Vorbis", "\x03vorbis" }, NOggCodec{ "OpusHead", "Opus", "OpusTags" }, NOggCodec{ "Speex   ", "Speex", "" }, NOggCodec{ "\x80theora", "Theora", "\x81theora" } };
    const auto found = std::ranges::find_if(CODECS, [&packet](const NOggCodec& codec)
                                            {
                                                return packet.startsWith(codec.start);
                                            });
    return found == CODECS.end() ? nullptr : &*found;
}

[[nodiscard]] std::span<const quint8> ToSpan(const QByteArray& data)
{
    return { reinterpret_cast<const quint8*>(data.constData()), static_cast<size_t>(data.size()) };
}

// A stream that can be unpacked
struct NPart
{
    NSound sound;
    QString title;
};

// Reads the packets of FLAC in front of the sound. They are the blocks of a FLAC file.
[[nodiscard]] std::optional<NPart> ReadFlac(const NFileReaderPtr& file, const NStreamPtr& stream, NAudioContent& content)
{
    constexpr quint8 LAST_FLAG = 0x80;
    constexpr quint8 TEXTS = 4;
    constexpr qsizetype HEAD_SIZE = 4;
    constexpr qsizetype FLAC_START = 9 + 4; // the mark, the version, the number of packets, and the mark of a FLAC file
    constexpr quint64 MAX_COUNT = 1ULL << 48;
    NFlacFormat::NInfo info;
    NSoundTags tags;
    quint64 size = 0;
    size_t index = 0;
    for(bool isLast = false; !isLast && index < stream->GetCount(); index++)
    {
        QByteArray packet = stream->ReadPacket(*file, index);
        size += static_cast<quint64>(packet.size());
        if(index == 0)
        {
            if(packet.startsWith("fLaC"))
            {
                continue;
            }
            packet = packet.mid(FLAC_START);
        }
        if(packet.size() < HEAD_SIZE || size > NSoundTags::MAX_SIZE)
        {
            ThrowDamaged();
        }
        const quint8 head = static_cast<quint8>(packet.front());
        const quint8 kind = head & ~LAST_FLAG;
        const QByteArray data = packet.mid(HEAD_SIZE);
        NFlacFormat::ReadBlock(kind, data, info, content);
        if(kind == TEXTS)
        {
            tags.ReadVorbis(data);
        }
        isLast = (head & LAST_FLAG) != 0;
    }
    if(index >= stream->GetCount())
    {
        return std::nullopt;
    }
    const quint64 total = std::min(info.count.value_or(stream->GetEnd()), MAX_COUNT);
    const std::optional<quint64> count = total == 0 ? std::nullopt : std::optional(total);
    NPart part;
    part.title = tags.Get(QStringLiteral("TITLE"));
    part.sound.format = info.format;
    part.sound.count = count;
    part.sound.open = [file, stream, index, count, format = info.format]
    {
        NSourcePtr source = std::make_unique<NFlacDecoder>(std::make_unique<NFileSource>(file, stream->GetPieces(index)), format, count);
        return source;
    };
    return part;
}

// Finds which samples of the packets are a part of the sound. first: the first packet with sound. skip: samples at the start that are not
void SetRange(const NStream& stream, size_t first, quint64 skip, NPacketSound& sound)
{
    // The first page with a position can say that the sound starts later, or that some samples have to go.
    quint64 start = 0;
    quint64 early = 0;
    size_t packet = first;
    quint64 sum = 0;
    for(const NStream::NMark& mark : stream.marks)
    {
        if(mark.packetEnd > first && mark.position != NOggFile::UNKNOWN)
        {
            for(; packet < mark.packetEnd; packet++)
            {
                sum += sound.counts[packet - first];
            }
            const bool isLast = mark.packetEnd == stream.GetCount();
            start = mark.position > sum ? mark.position - sum : 0;
            early = mark.position < sum && !isLast ? sum - mark.position : 0;
            break;
        }
    }
    const quint64 end = stream.GetEnd();
    sound.skip = skip + early;
    sound.count = end > 0 && end >= start + skip ? end - start - skip : std::numeric_limits<quint64>::max();
}

[[nodiscard]] NPart MakePart(const NFileReaderPtr& file, const NStreamPtr& stream, size_t first, NPacketSound sound, const NSoundTags& tags)
{
    sound.read = [file, stream, first](size_t index)
    {
        const QByteArray packet = stream->ReadPacket(*file, first + index);
        return packet;
    };
    NPart part;
    part.title = tags.Get(QStringLiteral("TITLE"));
    part.sound = NPacketSound::MakeSound(std::move(sound));
    return part;
}

[[nodiscard]] std::optional<NPart> ReadVorbis(const NFileReaderPtr& file, const NStreamPtr& stream, const NSoundTags& tags)
{
    constexpr size_t SETUP_PACKET = 2;
    constexpr size_t HEAD_COUNT = 3;
    if(stream->GetCount() <= HEAD_COUNT)
    {
        return std::nullopt;
    }
    const QByteArray head = stream->ReadPacket(*file, 0);
    const QByteArray setupPacket = stream->ReadPacket(*file, SETUP_PACKET);
    const std::shared_ptr<const NVorbisSetup> setup = NVorbisSetup::Read(ToSpan(head), ToSpan(setupPacket));
    NPacketSound sound;
    sound.format = NVorbisDecoder::GetFormat(*setup);
    size_t last = 0;
    for(size_t packet = HEAD_COUNT; packet < stream->GetCount(); packet++)
    {
        constexpr size_t PART = 4; // of a block that reaches into the next one
        const size_t size = setup->GetBlockSize(stream->starts[packet][0]).value_or(0);
        sound.counts.push_back(last == 0 || size == 0 ? 0 : static_cast<quint32>((last + size) / PART));
        last = size == 0 ? last : size;
    }
    SetRange(*stream, HEAD_COUNT, 0, sound);
    sound.makeDecoder = [setup]
    {
        NPacketDecoderPtr decoder = std::make_unique<NVorbisDecoder>(setup);
        return decoder;
    };
    sound.findStart = [](size_t index)
    {
        return index - std::min<size_t>(index, 1);
    };
    const NPart part = MakePart(file, stream, HEAD_COUNT, std::move(sound), tags);
    return part;
}

[[nodiscard]] std::optional<NPart> ReadOpus(const NFileReaderPtr& file, const NStreamPtr& stream, const NSoundTags& tags)
{
    constexpr size_t HEAD_COUNT = 2;
    const QByteArray packet = stream->ReadPacket(*file, 0);
    const std::optional<NOpusDecoder::NHead> head = NOpusDecoder::NHead::Read(ToSpan(packet));
    if(!head || stream->GetCount() <= HEAD_COUNT)
    {
        return std::nullopt;
    }
    NPacketSound sound;
    sound.format.rate = NOpusPacket::RATE;
    sound.format.channels = head->channels;
    for(size_t index = HEAD_COUNT; index < stream->GetCount(); index++)
    {
        const std::array<quint8, 2>& start = stream->starts[index];
        sound.counts.push_back(NOpusPacket::GetCount(start[0], start[1]));
    }
    SetRange(*stream, HEAD_COUNT, head->skip, sound);
    sound.makeDecoder = [head]
    {
        NPacketDecoderPtr decoder = std::make_unique<NOpusDecoder>(*head);
        return decoder;
    };
    const NPart part = MakePart(file, stream, HEAD_COUNT, std::move(sound), tags);
    return part;
}

}

QStringList NOggFormat::GetSuffixes() const
{
    return { QStringLiteral("ogg"), QStringLiteral("oga"), QStringLiteral("opus"), QStringLiteral("spx") };
}

bool NOggFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = file.Peek(0, 5) == QByteArray("OggS\0", 5);
    return isMatch;
}

NAudioContent NOggFormat::ReadContent(const NFileReaderPtr& file) const
{
    NAudioContent content;
    std::vector<NStream> streams = NOggFile::Read(*file, [](const QByteArray& packet)
                                                  {
                                                      const NOggCodec* const codec = FindCodec(packet);
                                                      return codec != nullptr && (codec->name == "FLAC" || codec->name == "Vorbis" || codec->name == "Opus");
                                                  });
    std::vector<NPart> parts;
    for(NStream& found : streams)
    {
        if(found.GetCount() == 0)
        {
            continue;
        }
        const NStreamPtr stream = std::make_shared<const NStream>(std::move(found));
        const QByteArray head = stream->ReadPacket(*file, 0);
        const NOggCodec* const codec = FindCodec(head);
        if(codec == nullptr)
        {
            continue;
        }
        content.codec = content.codec.isEmpty() ? QString::fromLatin1(codec->name) : content.codec;
        std::optional<NPart> part;
        if(codec->name == "FLAC")
        {
            part = ReadFlac(file, stream, content);
        }
        else if(stream->GetCount() > 1)
        {
            NSoundTags tags;
            const QByteArray texts = stream->ReadPacket(*file, 1);
            if(texts.startsWith(codec->tagStart))
            {
                const QByteArray list = texts.mid(codec->tagStart.size());
                tags.ReadVorbis(list);
                content.tags.ReadVorbis(list);
            }
            part = codec->name == "Vorbis" ? ReadVorbis(file, stream, tags) : codec->name == "Opus" ? ReadOpus(file, stream, tags)
                                                                                                    : std::nullopt;
        }
        if(part)
        {
            parts.push_back(std::move(*part));
        }
    }
    if(parts.empty())
    {
        return content;
    }
    if(parts.size() == 1)
    {
        content.sound = std::move(parts.front().sound);
        return content;
    }

    const NSoundFormat format = parts.front().sound.format;
    quint64 total = 0;
    for(const NPart& part : parts)
    {
        const NSoundFormat& other = part.sound.format;
        if(other.rate != format.rate || other.channels != format.channels || other.bits != format.bits || !part.sound.count)
        {
            ThrowUnsupported(QStringLiteral("Ogg"));
        }
        content.tracks.push_back({ static_cast<int>(content.tracks.size()) + 1, part.title, total });
        total += *part.sound.count;
    }
    NSound joined;
    joined.format = format;
    joined.count = total;
    const auto shared = std::make_shared<const std::vector<NPart>>(std::move(parts));
    joined.open = [shared, format]
    {
        std::vector<NStreamPart> sources;
        for(const NPart& part : *shared)
        {
            const auto open = [shared, &part]
            {
                NSourcePtr source = part.sound.open();
                return source;
            };
            sources.push_back({ open, *part.sound.count * format.GetFrameSize(), std::nullopt });
        }
        NSourcePtr source = std::make_unique<NJoinedSource>(std::move(sources));
        return source;
    };
    content.sound = std::move(joined);
    return content;
}

}
