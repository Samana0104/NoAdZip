#include "NFlacFormat.h"

#include "NByteParser.h"
#include "NFileSource.h"
#include "NFlacDecoder.h"
#include "NGamePack.h"
#include "NMemorySource.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 MAGIC_SIZE = 4;

enum NBlockKind
{
    INFO = 0,
    TEXTS = 4,
    CUE = 5,
    PICTURE = 6
};

void ReadInfo(NByteParser& parser, NFlacFormat::NInfo& info)
{
    constexpr quint64 FRAME_SIZES = 10;
    constexpr quint64 COUNT_MASK = (1ULL << 36) - 1;
    parser.Skip(FRAME_SIZES);
    const quint64 packed = parser.ReadBe64(); // 20 bits for the rate, 3 for the channels, 5 for the size of a sample, and 36 for the count
    info.format.rate = static_cast<quint32>(packed >> 44);
    info.format.channels = static_cast<unsigned>(packed >> 41 & 0x07) + 1;
    info.format.bits = static_cast<unsigned>(packed >> 36 & 0x1F) + 1;
    const quint64 count = packed & COUNT_MASK;
    info.count = count == 0 ? std::nullopt : std::optional(count);
    constexpr unsigned MIN_BITS = 4;
    if(info.format.rate == 0 || info.format.bits < MIN_BITS)
    {
        ThrowDamaged();
    }
}

// The tracks of a CD, without titles
void ReadCue(NByteParser& parser, std::vector<NSoundTrack>& tracks)
{
    constexpr quint64 HEAD_SIZE = 128 + 8 + 1 + 258;
    constexpr quint64 REST_SIZE = 12 + 1 + 13;
    constexpr quint64 INDEX_SIZE = 12;
    constexpr quint8 FIRST_END_NUMBER = 170; // the end of the disc
    parser.Skip(HEAD_SIZE);
    const quint8 count = parser.ReadU8();
    for(quint8 index = 0; index < count; index++)
    {
        const quint64 offset = parser.ReadBe64();
        const quint8 number = parser.ReadU8();
        parser.Skip(REST_SIZE);
        const quint8 indexCount = parser.ReadU8();
        std::optional<quint64> start;
        for(quint8 place = 0; place < indexCount; place++)
        {
            NByteParser item(parser.ReadBytes(INDEX_SIZE));
            const quint64 distance = item.ReadBe64();
            if(item.ReadU8() == 1)
            {
                start = distance;
            }
        }
        if(number < FIRST_END_NUMBER && start)
        {
            tracks.push_back({ number, {}, offset + *start });
        }
    }
}

// The number of samples, for files that do not know it because they were written to a pipe. Looks for the last frame.
[[nodiscard]] std::optional<quint64> FindCount(const NFileReader& file, quint64 start, quint64 end)
{
    constexpr quint64 MAX_TAIL_SIZE = 1024 * 1024;
    constexpr quint64 MAX_HEAD_SIZE = 16;
    const quint64 tailStart = end - std::min(MAX_TAIL_SIZE, end - start);
    const QByteArray tail = file.ReadBlock(tailStart, end - tailStart);
    std::optional<quint64> count;
    quint64 usualCount = 0; // of samples in one frame
    const auto readHead = [](const QByteArray& bytes)
    {
        const NInputPtr input = MakeInput(std::make_unique<NMemorySource>(bytes));
        NMsbBitReader bits(*input);
        const std::optional<NFlacFrame::NHead> head = NFlacFrame::ReadHead(bits);
        return head;
    };
    const std::optional<NFlacFrame::NHead> first = readHead(file.Peek(start, MAX_HEAD_SIZE));
    usualCount = first ? first->count : 0;
    for(qsizetype pos = tail.size() - 1; pos > 0 && !count; pos--)
    {
        pos = tail.lastIndexOf('\xFF', pos);
        if(pos < 0)
        {
            break;
        }
        const quint8 next = static_cast<quint8>(tail.mid(pos + 1, 1).append('\0').at(0));
        const std::optional<NFlacFrame::NHead> head = (next & 0xFE) == 0xF8 ? readHead(tail.mid(pos, MAX_HEAD_SIZE)) : std::nullopt;
        if(head)
        {
            count = head->number * (head->isVariable ? 1 : usualCount) + head->count;
        }
    }
    return count;
}

}

QStringList NFlacFormat::GetSuffixes() const
{
    return { QStringLiteral("flac") };
}

bool NFlacFormat::IsMatch(const NFileReader& file) const
{
    NSoundTags tags;
    const quint64 start = file.Peek(0, 3) == "ID3" ? tags.ReadStart(file) : 0;
    const bool isMatch = file.Peek(start, MAGIC_SIZE) == "fLaC";
    return isMatch;
}

void NFlacFormat::ReadBlock(quint8 kind, const QByteArray& data, NInfo& info, NAudioContent& content)
{
    NByteParser parser(data);
    switch(kind)
    {
    case INFO:
        ReadInfo(parser, info);
        break;
    case TEXTS:
        content.tags.ReadVorbis(data);
        break;
    case CUE:
        ReadCue(parser, content.tracks);
        break;
    case PICTURE:
        content.tags.ReadFlacPicture(data);
        break;
    default:
        break;
    }
}

NAudioContent NFlacFormat::ReadContent(const NFileReaderPtr& file) const
{
    constexpr quint64 HEAD_SIZE = 4;
    constexpr quint8 LAST_FLAG = 0x80;
    NAudioContent content;
    NInfo info;
    quint64 pos = content.tags.ReadStart(*file) + MAGIC_SIZE;
    quint64 end = file->GetSize();
    bool isLast = false;
    bool hasInfo = false;
    while(!isLast)
    {
        NByteParser head(file->ReadBlock(pos, HEAD_SIZE));
        const quint32 value = head.ReadBe32();
        const quint8 kind = static_cast<quint8>(value >> 24) & ~LAST_FLAG;
        const quint32 size = value & 0xFFFFFF;
        isLast = (value >> 24 & LAST_FLAG) != 0;
        pos += HEAD_SIZE;
        if(kind == INFO || kind == TEXTS || kind == CUE || kind == PICTURE)
        {
            ReadBlock(kind, file->ReadBlock(pos, size), info, content);
        }
        hasInfo = hasInfo || kind == INFO;
        pos += size;
    }
    if(!hasInfo || pos > end)
    {
        ThrowDamaged();
    }
    end = std::max(pos, content.tags.ReadEnd(*file));
    if(!info.count)
    {
        info.count = FindCount(*file, pos, end);
    }
    if(!content.tags.GetCue().isEmpty())
    {
        content.tracks.clear(); // the text knows the titles too
    }
    content.sound = NSound{ info.format, info.count, [file, pos, end, info]
                            {
                                NSourcePtr source = std::make_unique<NFlacDecoder>(std::make_unique<NFileSource>(file, pos, end - pos), info.format, info.count);
                                return source;
                            },
                            0,
                            {},
                            {} };
    return content;
}

}
