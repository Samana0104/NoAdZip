#include "NOggFormat.h"

#include <QMap>

#include "NByteParser.h"
#include "NFileSource.h"
#include "NFlacDecoder.h"
#include "NFlacFormat.h"
#include "NJoinedSource.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 PAGE_HEAD_SIZE = 27;
constexpr size_t MAX_SEGMENTS = 255;

struct NPage
{
    quint8 flags = 0;
    quint64 end = 0;     // samples until here, or whatever the codec counts
    quint32 number = 0;  // of the stream
    QByteArray segments; // sizes. A packet ends with one that is smaller than 255.
    NExtent data;
};

[[nodiscard]] std::optional<NPage> ReadPage(const NFileReader& file, quint64 pos)
{
    constexpr quint64 COUNTER_SIZE = 8; // the number of the page, and its checksum
    const QByteArray start = file.Peek(pos, PAGE_HEAD_SIZE + MAX_SEGMENTS);
    if(static_cast<quint64>(start.size()) < PAGE_HEAD_SIZE || !start.startsWith("OggS"))
    {
        return std::nullopt;
    }
    NPage page;
    NByteParser parser(start);
    parser.Skip(5);
    page.flags = parser.ReadU8();
    page.end = parser.ReadLe64();
    page.number = parser.ReadLe32();
    parser.Skip(COUNTER_SIZE);
    const quint8 count = parser.ReadU8();
    if(count > parser.GetLeft())
    {
        return std::nullopt;
    }
    page.segments = parser.ReadBytes(count);
    page.data.offset = pos + parser.GetPos();
    for(const char size : std::as_const(page.segments))
    {
        page.data.size += static_cast<quint8>(size);
    }
    return page;
}

// One of the streams in the file. Radio stations and some albums put one behind another.
struct NOggStream
{
    QByteArray codec;
    bool isFlac = false;
    bool isReady = false; // the packets in front of the sound were read
    QByteArray packet;    // the start of the next one
    size_t packetCount = 0;
    NFlacFormat::NInfo info;
    NSoundTags tags;
    std::vector<NExtent> pages;
    quint64 count = 0; // of samples
};

// The names that the first packets start with
struct NOggCodec
{
    QByteArray start;
    QByteArray name;
    QByteArray tagStart; // of the packet with the texts
};

[[nodiscard]] const NOggCodec* FindCodec(const QByteArray& packet)
{
    static const std::array CODECS{ NOggCodec{ "\x01vorbis", "Vorbis", "\x03vorbis" }, NOggCodec{ "OpusHead", "Opus", "OpusTags" }, NOggCodec{ "Speex   ", "Speex", "" }, NOggCodec{ "\x80theora", "Theora", "\x81theora" } };
    const auto found = std::ranges::find_if(CODECS, [&packet](const NOggCodec& codec)
                                            {
                                                return packet.startsWith(codec.start);
                                            });
    return found == CODECS.end() ? nullptr : &*found;
}

class NOggParser final
{
public:
    explicit NOggParser(NAudioContent& content)
        : content(&content)
    {
    }

    void Parse(const NFileReader& file)
    {
        constexpr quint8 START_FLAG = 2;
        constexpr size_t MAX_STREAMS = 10'000;
        std::optional<NPage> page = ReadPage(file, 0);
        while(page && page->data.size <= file.GetSize() - std::min(page->data.offset, file.GetSize()))
        {
            if((page->flags & START_FLAG) != 0 && this->streams.size() < MAX_STREAMS)
            {
                this->current[page->number] = this->streams.size();
                this->streams.push_back({});
            }
            const auto stream = this->current.constFind(page->number);
            if(stream != this->current.constEnd())
            {
                AddPage(file, *page, this->streams[*stream]);
            }
            // Only FLAC needs all pages.
            const bool isDone = std::ranges::all_of(this->streams, [](const NOggStream& candidate)
                                                    {
                                                        return candidate.isReady && !candidate.isFlac;
                                                    });
            page = isDone ? std::nullopt : ReadPage(file, page->data.offset + page->data.size);
        }
    }

    [[nodiscard]] std::vector<NOggStream>& GetStreams()
    {
        return this->streams;
    }

private:
    void AddPage(const NFileReader& file, const NPage& page, NOggStream& stream)
    {
        constexpr quint8 LAST_SEGMENT_SIZE = 255;
        constexpr quint64 UNKNOWN = std::numeric_limits<quint64>::max();
        if(stream.isReady)
        {
            if(stream.isFlac)
            {
                stream.pages.push_back(page.data);
                stream.count = page.end == UNKNOWN ? stream.count : page.end;
            }
            return;
        }
        const QByteArray data = file.ReadBlock(page.data.offset, page.data.size);
        qsizetype pos = 0;
        for(const char segment : page.segments)
        {
            const quint8 size = static_cast<quint8>(segment);
            stream.packet += QByteArrayView(data).sliced(pos, size);
            pos += size;
            this->headSize += size;
            if(this->headSize > NSoundTags::MAX_SIZE)
            {
                ThrowDamaged();
            }
            if(size < LAST_SEGMENT_SIZE && !stream.isReady)
            {
                AddPacket(std::exchange(stream.packet, {}), stream);
            }
        }
    }

    void AddPacket(const QByteArray& packet, NOggStream& stream)
    {
        constexpr qsizetype FLAC_START = 9; // the mark, the version, and the number of packets
        constexpr qsizetype MARK_SIZE = 4;
        const size_t index = stream.packetCount++;
        if(index == 0)
        {
            const NOggCodec* const codec = FindCodec(packet);
            const bool isOld = packet == "fLaC";
            stream.isFlac = isOld || packet.startsWith("\x7F"
                                                       "FLAC");
            stream.codec = stream.isFlac ? QByteArray("FLAC") : codec == nullptr ? QByteArray()
                                                                                 : codec->name;
            stream.isReady = !stream.isFlac && codec == nullptr;
            this->content->codec = this->content->codec.isEmpty() ? QString::fromLatin1(stream.codec) : this->content->codec;
            this->tagStart = codec == nullptr ? QByteArray() : codec->tagStart;
            if(stream.isFlac && !isOld)
            {
                AddFlacBlock(packet.mid(FLAC_START + MARK_SIZE), stream);
            }
        }
        else if(stream.isFlac)
        {
            AddFlacBlock(packet, stream);
        }
        else
        {
            if(packet.startsWith(this->tagStart))
            {
                this->content->tags.ReadVorbis(packet.mid(this->tagStart.size()));
            }
            stream.isReady = true;
        }
    }

    void AddFlacBlock(const QByteArray& packet, NOggStream& stream)
    {
        constexpr quint8 LAST_FLAG = 0x80;
        constexpr quint8 TEXTS = 4;
        constexpr qsizetype HEAD_SIZE = 4;
        if(packet.size() < HEAD_SIZE)
        {
            ThrowDamaged();
        }
        const quint8 head = static_cast<quint8>(packet.front());
        const quint8 kind = head & ~LAST_FLAG;
        const QByteArray data = packet.mid(HEAD_SIZE);
        NFlacFormat::ReadBlock(kind, data, stream.info, *this->content);
        if(kind == TEXTS)
        {
            stream.tags.ReadVorbis(data);
        }
        stream.isReady = (head & LAST_FLAG) != 0;
    }

    NAudioContent* content;
    std::vector<NOggStream> streams;
    QMap<quint32, size_t> current; // the last stream with each number
    QByteArray tagStart;
    quint64 headSize = 0; // of all packets that were kept
};

[[nodiscard]] NSourcePtr OpenStream(const NFileReaderPtr& file, const NOggStream& stream, std::optional<quint64> count)
{
    NSourcePtr source = std::make_unique<NFlacDecoder>(std::make_unique<NFileSource>(file, stream.pages), stream.info.format, count);
    return source;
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
    NOggParser parser(content);
    parser.Parse(*file);
    std::vector<NOggStream>& streams = parser.GetStreams();
    std::erase_if(streams, [](const NOggStream& stream)
                  {
                      return !stream.isFlac || stream.pages.empty();
                  });
    if(streams.empty())
    {
        return content;
    }
    const NSoundFormat format = streams.front().info.format;
    quint64 total = 0;
    std::vector<NSoundTrack> tracks;
    for(NOggStream& stream : streams)
    {
        const NSoundFormat& other = stream.info.format;
        if(other.rate != format.rate || other.channels != format.channels || other.bits != format.bits)
        {
            ThrowUnsupported(QStringLiteral("Ogg"));
        }
        constexpr quint64 MAX_COUNT = 1ULL << 48;
        stream.count = std::min(stream.info.count.value_or(stream.count), MAX_COUNT);
        tracks.push_back({ static_cast<int>(tracks.size()) + 1, stream.tags.Get(QStringLiteral("TITLE")), total });
        total += stream.count;
    }
    const auto shared = std::make_shared<const std::vector<NOggStream>>(std::move(streams));
    if(shared->size() == 1)
    {
        const std::optional<quint64> count = total == 0 ? std::nullopt : std::optional(total);
        content.sound = NSound{ format, count, [file, shared, count]
                                {
                                    NSourcePtr source = OpenStream(file, shared->front(), count);
                                    return source;
                                },
                                0,
                                {},
                                {} };
        return content;
    }
    content.tracks = std::move(tracks);
    content.sound = NSound{ format, total, [file, shared, format]
                            {
                                std::vector<NStreamPart> parts;
                                for(const NOggStream& stream : *shared)
                                {
                                    const auto open = [file, shared, &stream]
                                    {
                                        NSourcePtr source = OpenStream(file, stream, stream.count);
                                        return source;
                                    };
                                    parts.push_back({ open, stream.count * format.GetFrameSize(), std::nullopt });
                                }
                                NSourcePtr source = std::make_unique<NJoinedSource>(std::move(parts));
                                return source;
                            },
                            0,
                            {},
                            {} };
    return content;
}

}
