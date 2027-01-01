#include "NOggFile.h"

#include <QMap>

#include "NArchiveError.h"
#include "NByteParser.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 PAGE_HEAD_SIZE = 27;
constexpr size_t MAX_SEGMENTS = 255;

struct NPage
{
    quint8 flags = 0;
    quint64 position = 0;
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
    page.position = parser.ReadLe64();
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

// Some files have damaged pages. Returns the place of the next good one.
[[nodiscard]] std::optional<quint64> FindPage(const NFileReader& file, quint64 pos)
{
    constexpr quint64 MAX_DISTANCE = 256 * 1024;
    const QByteArray data = file.Peek(pos, MAX_DISTANCE);
    const qsizetype found = data.indexOf("OggS");
    return found < 0 ? std::nullopt : std::optional(pos + static_cast<quint64>(found));
}

void AddPage(const NFileReader& file, const NPage& page, NOggFile::NStream& stream)
{
    constexpr quint8 CONTINUED_FLAG = 1;
    constexpr quint8 LAST_SEGMENT_SIZE = 255;
    size_t firstSegment = 0;
    quint64 offset = page.data.offset;
    const bool hasOpen = stream.pieces.size() > (stream.ends.empty() ? 0 : stream.ends.back());
    if((page.flags & CONTINUED_FLAG) != 0 && !hasOpen)
    {
        // The start of this packet is lost.
        bool isLast = false;
        while(firstSegment < static_cast<size_t>(page.segments.size()) && !isLast)
        {
            const quint8 size = static_cast<quint8>(page.segments[static_cast<qsizetype>(firstSegment++)]);
            offset += size;
            isLast = size < LAST_SEGMENT_SIZE;
        }
    }
    else if((page.flags & CONTINUED_FLAG) == 0 && hasOpen)
    {
        stream.pieces.resize(stream.ends.empty() ? 0 : stream.ends.back()); // The end of a packet is lost.
    }
    quint64 size = 0;
    for(size_t index = firstSegment; index < static_cast<size_t>(page.segments.size()); index++)
    {
        const quint8 segment = static_cast<quint8>(page.segments[static_cast<qsizetype>(index)]);
        size += segment;
        const bool isEnd = segment < LAST_SEGMENT_SIZE;
        if(isEnd || index + 1 == static_cast<size_t>(page.segments.size()))
        {
            stream.pieces.push_back({ offset, size });
            offset += size;
            size = 0;
        }
        if(isEnd)
        {
            const quint32 first = stream.ends.empty() ? 0 : stream.ends.back();
            stream.ends.push_back(static_cast<quint32>(stream.pieces.size()));
            const NExtent& piece = stream.pieces[first];
            const QByteArray start = file.Peek(piece.offset, std::min<quint64>(piece.size, 2));
            stream.starts.push_back({ start.isEmpty() ? quint8{ 0 } : static_cast<quint8>(start[0]), start.size() < 2 ? quint8{ 0 } : static_cast<quint8>(start[1]) });
        }
    }
    stream.marks.push_back({ stream.ends.size(), page.position });
}

}

size_t NOggFile::NStream::GetCount() const
{
    return this->ends.size();
}

QByteArray NOggFile::NStream::ReadPacket(const NFileReader& file, size_t index) const
{
    constexpr quint64 MAX_SIZE = 256ULL * 1024 * 1024;
    const size_t first = index == 0 ? 0 : this->ends[index - 1];
    QByteArray packet;
    for(size_t piece = first; piece < this->ends[index]; piece++)
    {
        if(static_cast<quint64>(packet.size()) + this->pieces[piece].size > MAX_SIZE)
        {
            ThrowDamaged();
        }
        packet += file.ReadBlock(this->pieces[piece].offset, this->pieces[piece].size);
    }
    return packet;
}

std::vector<NExtent> NOggFile::NStream::GetPieces(size_t firstPacket) const
{
    const size_t first = firstPacket == 0 ? 0 : this->ends[std::min(firstPacket, this->ends.size()) - 1];
    return { this->pieces.begin() + static_cast<ptrdiff_t>(first), this->pieces.end() };
}

quint64 NOggFile::NStream::GetEnd() const
{
    const auto found = std::find_if(this->marks.rbegin(), this->marks.rend(), [](const NMark& mark)
                                    {
                                        return mark.position != UNKNOWN;
                                    });
    return found == this->marks.rend() ? 0 : found->position;
}

std::vector<NOggFile::NStream> NOggFile::Read(const NFileReader& file, const NCanUse& canUse)
{
    constexpr quint8 START_FLAG = 2;
    constexpr size_t MAX_STREAMS = 10'000;
    constexpr size_t TAG_COUNT = 2; // packets of a stream that nobody needs: its head, and its texts
    std::vector<NStream> streams;
    QMap<quint32, size_t> current; // the last stream with each number
    std::optional<NPage> page = ReadPage(file, 0);
    while(page && page->data.offset <= file.GetSize())
    {
        const bool isCut = page->data.size > file.GetSize() - page->data.offset;
        if(isCut)
        {
            break;
        }
        if((page->flags & START_FLAG) != 0 && streams.size() < MAX_STREAMS)
        {
            current[page->number] = streams.size();
            streams.emplace_back().number = page->number;
        }
        const auto place = current.constFind(page->number);
        if(place != current.constEnd())
        {
            NStream& stream = streams[*place];
            const bool isFirst = stream.GetCount() == 0;
            if(stream.isUsed || stream.GetCount() < TAG_COUNT)
            {
                AddPage(file, *page, stream);
            }
            if(isFirst && stream.GetCount() > 0)
            {
                stream.isUsed = canUse(stream.ReadPacket(file, 0));
            }
        }
        const bool isDone = std::ranges::all_of(streams, [](const NStream& stream)
                                                {
                                                    return !stream.isUsed && stream.GetCount() >= TAG_COUNT;
                                                });
        const quint64 next = page->data.offset + page->data.size;
        page = isDone ? std::nullopt : ReadPage(file, next);
        if(!page && !isDone && next < file.GetSize())
        {
            const std::optional<quint64> found = FindPage(file, next);
            page = found ? ReadPage(file, *found) : std::nullopt;
        }
    }
    return streams;
}

}
