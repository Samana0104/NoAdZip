#include "NMp4File.h"

#include "NArchiveError.h"
#include "NByteParser.h"
#include "NGamePack.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 BOX_HEAD_SIZE = 8;
constexpr quint64 FLAGS_SIZE = 4; // version and flags at the start of most boxes

// Skips the flags, and when something was made and changed.
void SkipDates(NByteParser& parser)
{
    const bool isLong = parser.ReadU8() != 0;
    parser.Skip(FLAGS_SIZE - 1 + (isLong ? 2 * sizeof(quint64) : 2 * sizeof(quint32)));
}

}

std::vector<NMp4File::NBox> NMp4File::ReadBoxes(const QByteArray& data)
{
    std::vector<NBox> boxes;
    NByteParser parser(data);
    while(parser.GetLeft() >= BOX_HEAD_SIZE)
    {
        quint64 size = parser.ReadBe32();
        NBox box;
        box.kind = parser.ReadBytes(4);
        quint64 headSize = BOX_HEAD_SIZE;
        if(size == 1)
        {
            size = parser.ReadBe64();
            headSize += sizeof(quint64);
        }
        size = size == 0 ? headSize + parser.GetLeft() : size;
        if(size < headSize || size - headSize > parser.GetLeft())
        {
            break; // the user data can end with zeros
        }
        box.data = parser.ReadBytes(size - headSize);
        boxes.push_back(std::move(box));
    }
    return boxes;
}

QByteArray NMp4File::Find(const std::vector<NBox>& boxes, const QByteArray& kind)
{
    const auto found = std::ranges::find(boxes, kind, &NBox::kind);
    return found == boxes.end() ? QByteArray() : found->data;
}

NMp4File::NMp4File(const NFileReader& file)
{
    constexpr quint64 MAX_TABLE_SIZE = 256ULL * 1024 * 1024;
    QByteArray table;
    bool hasFragments = false;
    quint64 pos = 0;
    while(table.isEmpty() && file.GetSize() - pos >= BOX_HEAD_SIZE)
    {
        NByteParser head(file.Peek(pos, BOX_HEAD_SIZE + sizeof(quint64)));
        quint64 size = head.ReadBe32();
        const QByteArray kind = head.ReadBytes(4);
        quint64 headSize = BOX_HEAD_SIZE;
        if(size == 1)
        {
            size = head.ReadBe64();
            headSize += sizeof(quint64);
        }
        size = size == 0 ? file.GetSize() - pos : size;
        if(size < headSize || size > file.GetSize() - pos)
        {
            ThrowDamaged();
        }
        if(kind == "moov")
        {
            if(size > MAX_TABLE_SIZE)
            {
                throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
            }
            table = file.ReadBlock(pos + headSize, size - headSize);
        }
        pos += size;
    }
    const std::vector<NBox> boxes = ReadBoxes(table);
    const QByteArray movieHead = Find(boxes, "mvhd");
    if(!movieHead.isEmpty())
    {
        NByteParser parser(movieHead);
        SkipDates(parser);
        this->timeScale = std::max(parser.ReadBe32(), 1U);
    }
    for(const NBox& box : boxes)
    {
        if(box.kind == "trak")
        {
            ReadTrack(box.data);
        }
        else if(box.kind == "udta")
        {
            this->userData = box.data;
        }
        hasFragments = hasFragments || box.kind == "mvex";
    }
    const bool isEmpty = std::ranges::all_of(this->tracks, [](const NTrack& track)
                                             {
                                                 return track.samples.empty();
                                             });
    if(hasFragments && isEmpty && std::ranges::find(this->tracks, "vide", &NTrack::kind) == this->tracks.end())
    {
        ThrowUnsupported(QStringLiteral("fragmented MP4"));
    }
}

const std::vector<NMp4File::NTrack>& NMp4File::GetTracks() const
{
    return this->tracks;
}

const QByteArray& NMp4File::GetUserData() const
{
    return this->userData;
}

void NMp4File::ReadTrack(const QByteArray& data)
{
    NTrack track;
    const std::vector<NBox> boxes = ReadBoxes(data);
    NByteParser head(Find(boxes, "tkhd"));
    SkipDates(head);
    track.number = head.ReadBe32();
    NByteParser links(Find(ReadBoxes(Find(boxes, "tref")), "chap"));
    while(links.GetLeft() >= sizeof(quint32))
    {
        track.chapters.push_back(links.ReadBe32());
    }
    const std::vector<NBox> media = ReadBoxes(Find(boxes, "mdia"));
    NByteParser mediaHead(Find(media, "mdhd"));
    SkipDates(mediaHead);
    track.timeScale = std::max(mediaHead.ReadBe32(), 1U);
    track.kind = Find(media, "hdlr").mid(8, 4);
    const std::vector<NBox> tables = ReadBoxes(Find(ReadBoxes(Find(media, "minf")), "stbl"));
    ReadCodec(Find(tables, "stsd"), track);
    if(track.kind == "soun" || track.kind == "text")
    {
        ReadSamples(tables, track);
        ReadEdits(Find(ReadBoxes(Find(boxes, "edts")), "elst"), track);
    }
    this->tracks.push_back(std::move(track));
}

// Only understands a single piece, which cuts off what encoders add at both ends.
void NMp4File::ReadEdits(const QByteArray& data, NTrack& track) const
{
    constexpr quint64 ITEM_SIZE = 12;
    constexpr quint64 LONG_ITEM_SIZE = 20;
    NByteParser parser(data);
    if(data.isEmpty())
    {
        return;
    }
    const bool isLong = parser.ReadU8() != 0;
    parser.Skip(FLAGS_SIZE - 1);
    const quint32 count = parser.ReadBe32();
    if(count != 1 || parser.GetLeft() < (isLong ? LONG_ITEM_SIZE : ITEM_SIZE))
    {
        return;
    }
    const quint64 length = isLong ? parser.ReadBe64() : parser.ReadBe32();
    const qint64 start = isLong ? static_cast<qint64>(parser.ReadBe64()) : static_cast<qint32>(parser.ReadBe32());
    if(start >= 0)
    {
        track.skip = static_cast<quint64>(start);
        // Files that are made for streaming do not know how long they are.
        track.length = length == 0 ? std::nullopt : std::optional(static_cast<quint64>(std::llround(static_cast<double>(length) * track.timeScale / this->timeScale)));
    }
}

void NMp4File::ReadCodec(const QByteArray& data, NTrack& track)
{
    constexpr quint64 START_SIZE = 8; // reserved, and where the data is
    if(data.size() < static_cast<qsizetype>(FLAGS_SIZE + sizeof(quint32)))
    {
        return;
    }
    const std::vector<NBox> entries = ReadBoxes(data.mid(FLAGS_SIZE + sizeof(quint32)));
    if(entries.empty())
    {
        return;
    }
    track.codec = entries.front().kind;
    if(track.kind == "soun")
    {
        NByteParser parser(entries.front().data);
        parser.Skip(START_SIZE);
        const quint16 version = parser.ReadBe16(); // only QuickTime uses others than 0
        parser.Skip(6);
        track.channels = parser.ReadBe16();
        parser.Skip(6);
        track.rate = parser.ReadBe32() >> 16;
        constexpr quint64 MORE_SIZE = 16;
        parser.Skip(version == 1 ? MORE_SIZE : 0);
        track.setup = parser.ReadBytes(parser.GetLeft());
    }
}

void NMp4File::ReadSamples(const std::vector<NBox>& boxes, NTrack& track)
{
    NByteParser sizes(Find(boxes, "stsz"));
    if(sizes.GetLeft() == 0)
    {
        return;
    }
    sizes.Skip(FLAGS_SIZE);
    const quint32 fixedSize = sizes.ReadBe32();
    const quint32 count = sizes.ReadBe32();
    if(count == 0 || (fixedSize != 0 && count > NGamePack::MAX_FILES))
    {
        return; // samples of plain sound, one by one
    }
    NGamePack::CheckCount(count, fixedSize == 0 ? sizeof(quint32) : 0, sizes.GetLeft());

    // Groups of samples have one position. Another table says how many samples each group has.
    const QByteArray longTable = Find(boxes, "co64");
    const bool isLong = !longTable.isEmpty();
    NByteParser places(isLong ? longTable : Find(boxes, "stco"));
    places.Skip(FLAGS_SIZE);
    const quint32 groupCount = places.ReadBe32();
    NGamePack::CheckCount(groupCount, isLong ? sizeof(quint64) : sizeof(quint32), places.GetLeft());
    NByteParser groups(Find(boxes, "stsc"));
    groups.Skip(FLAGS_SIZE + sizeof(quint32));
    constexpr quint64 GROUP_ITEM_SIZE = 12;
    quint32 inGroup = 0;
    quint32 nextFirst = groups.GetLeft() >= GROUP_ITEM_SIZE ? groups.ReadBe32() : 0;
    for(quint32 group = 1; group <= groupCount && track.samples.size() < count; group++)
    {
        if(group == nextFirst)
        {
            inGroup = groups.ReadBe32();
            groups.Skip(sizeof(quint32));
            nextFirst = groups.GetLeft() >= GROUP_ITEM_SIZE ? groups.ReadBe32() : 0;
        }
        quint64 place = isLong ? places.ReadBe64() : places.ReadBe32();
        for(quint32 index = 0; index < inGroup && track.samples.size() < count; index++)
        {
            const quint32 size = fixedSize == 0 ? sizes.ReadBe32() : fixedSize;
            track.samples.push_back({ place, size });
            place += size;
        }
    }

    NByteParser times(Find(boxes, "stts"));
    times.Skip(FLAGS_SIZE);
    const quint32 timeCount = times.ReadBe32();
    NGamePack::CheckCount(timeCount, 2 * sizeof(quint32), times.GetLeft());
    for(quint32 index = 0; index < timeCount; index++)
    {
        const quint32 repeated = times.ReadBe32();
        track.times.push_back({ repeated, times.ReadBe32() });
    }
}

}
