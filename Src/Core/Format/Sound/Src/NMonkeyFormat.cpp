#include "NMonkeyFormat.h"

#include "NByteParser.h"
#include "NGamePack.h"
#include "NMonkeyFrame.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 WORD_SIZE = 4;
constexpr int NEW_VERSION = 3980; // starts with a list of sizes

// Where everything is
struct NLayout
{
    NMonkeyFrame::NSettings settings;
    quint32 frameCount = 0;
    quint32 frameSize = 0; // samples in each channel
    quint32 lastFrameSize = 0;
    quint64 tablePos = 0;
    quint64 tableCount = 0;
    quint64 framesPos = 0;
    NExtent wavHead;
    quint64 wavTailSize = 0;
};

[[nodiscard]] NLayout ReadNewLayout(const NFileReader& file, quint64 pos)
{
    constexpr quint64 LIST_SIZE = 36;
    constexpr quint64 HEAD_SIZE = 24;
    NByteParser list(file.ReadBlock(pos, LIST_SIZE));
    NLayout layout;
    list.Skip(4);
    layout.settings.version = list.ReadLe16();
    list.Skip(2);
    const quint32 listSize = list.ReadLe32();
    const quint32 headSize = list.ReadLe32();
    const quint32 tableSize = list.ReadLe32();
    layout.wavHead.size = list.ReadLe32();
    list.Skip(2 * WORD_SIZE); // size of the frames
    layout.wavTailSize = list.ReadLe32();
    NByteParser head(file.ReadBlock(pos + listSize, HEAD_SIZE));
    NSoundFormat& format = layout.settings.format;
    layout.settings.level = head.ReadLe16();
    head.Skip(2);
    layout.frameSize = head.ReadLe32();
    layout.lastFrameSize = head.ReadLe32();
    layout.frameCount = head.ReadLe32();
    format.bits = head.ReadLe16();
    format.channels = head.ReadLe16();
    format.rate = head.ReadLe32();
    layout.tablePos = pos + listSize + headSize;
    layout.tableCount = tableSize / WORD_SIZE;
    layout.wavHead.offset = layout.tablePos + tableSize;
    layout.framesPos = layout.wavHead.offset + layout.wavHead.size;
    return layout;
}

[[nodiscard]] NLayout ReadOldLayout(const NFileReader& file, quint64 pos)
{
    constexpr quint64 HEAD_SIZE = 32;
    constexpr quint32 HAS_8_BITS = 1;
    constexpr quint32 HAS_PEAK = 4;
    constexpr quint32 HAS_24_BITS = 8;
    constexpr quint32 HAS_TABLE_SIZE = 16;
    constexpr quint32 HAS_NO_WAV_HEAD = 32;
    constexpr quint32 SMALL_FRAME = 9216;
    constexpr int LARGE_VERSION = 3950; // the frames became larger
    constexpr int MIDDLE_VERSION = 3900;
    constexpr int EXTRA_HIGH = 4000;
    constexpr int OFFSET_VERSION = 3810; // older ones have a second table
    NByteParser head(file.ReadBlock(pos, HEAD_SIZE));
    NLayout layout;
    NSoundFormat& format = layout.settings.format;
    head.Skip(4);
    const int version = head.ReadLe16();
    layout.settings.version = version;
    layout.settings.level = head.ReadLe16();
    const quint32 flags = head.ReadLe16();
    format.channels = head.ReadLe16();
    format.rate = head.ReadLe32();
    layout.wavHead.size = head.ReadLe32();
    layout.wavTailSize = head.ReadLe32();
    layout.frameCount = head.ReadLe32();
    layout.lastFrameSize = head.ReadLe32();
    format.bits = (flags & HAS_8_BITS) != 0 ? 8 : (flags & HAS_24_BITS) != 0 ? 24
                                                                             : 16;
    layout.frameSize = version >= LARGE_VERSION ? SMALL_FRAME * 32 : version >= MIDDLE_VERSION || layout.settings.level >= EXTRA_HIGH ? SMALL_FRAME * 8
                                                                                                                                      : SMALL_FRAME;
    pos += HEAD_SIZE + ((flags & HAS_PEAK) != 0 ? WORD_SIZE : 0);
    layout.tableCount = layout.frameCount;
    if((flags & HAS_TABLE_SIZE) != 0)
    {
        layout.tableCount = NByteParser(file.ReadBlock(pos, WORD_SIZE)).ReadLe32();
        pos += WORD_SIZE;
    }
    layout.wavHead.offset = pos;
    layout.wavHead.size = (flags & HAS_NO_WAV_HEAD) != 0 ? 0 : layout.wavHead.size;
    layout.tablePos = pos + layout.wavHead.size;
    layout.framesPos = layout.tablePos + layout.tableCount * WORD_SIZE + (version < OFFSET_VERSION ? layout.frameCount : 0);
    return layout;
}

struct NFrame
{
    NExtent data;
    size_t skippedBits = 0;
};

// Frames do not have to start with a whole word.
[[nodiscard]] std::vector<NFrame> ReadFrames(const NFileReader& file, const NLayout& layout, quint64 start, quint64 end)
{
    constexpr int OFFSET_VERSION = 3810;
    constexpr quint64 MAX_OFFSET = 31;
    NGamePack::CheckCount(layout.tableCount, WORD_SIZE, file.GetSize());
    if(layout.frameCount == 0 || layout.frameCount > layout.tableCount || layout.framesPos > end)
    {
        ThrowDamaged();
    }
    NByteParser table(file.ReadBlock(layout.tablePos, layout.frameCount * WORD_SIZE));
    const bool hasOffsets = layout.settings.version < OFFSET_VERSION;
    const QByteArray offsets = hasOffsets ? file.ReadBlock(layout.framesPos - layout.frameCount, layout.frameCount) : QByteArray();
    std::vector<quint64> places;
    quint64 high = 0; // of files that are larger than 4 GB
    quint32 last = 0;
    for(quint32 index = 0; index < layout.frameCount; index++)
    {
        const quint32 low = table.ReadLe32();
        high += low < last ? 1ULL << 32 : 0;
        last = low;
        places.push_back(index == 0 ? layout.framesPos : start + high + low);
    }
    std::vector<NFrame> frames;
    for(size_t index = 0; index < places.size(); index++)
    {
        const quint64 place = places[index];
        if(place < layout.framesPos)
        {
            ThrowDamaged();
        }
        const quint64 skipped = (place - layout.framesPos) % WORD_SIZE;
        const quint64 frameEnd = index + 1 < places.size() ? places[index + 1] : std::max(end, place);
        NFrame frame;
        frame.data.offset = place - skipped;
        frame.skippedBits = static_cast<size_t>(skipped * 8);
        // The last word can belong to the next frame too.
        const quint64 size = frameEnd < place ? 0 : frameEnd - frame.data.offset;
        frame.data.size = (size + WORD_SIZE - 1) / WORD_SIZE * WORD_SIZE + (hasOffsets ? WORD_SIZE : 0);
        if(hasOffsets)
        {
            frame.skippedBits += std::min<quint64>(static_cast<quint8>(offsets.at(static_cast<qsizetype>(index))), MAX_OFFSET);
        }
        frames.push_back(frame);
    }
    return frames;
}

}

QStringList NMonkeyFormat::GetSuffixes() const
{
    return { QStringLiteral("ape"), QStringLiteral("apl") };
}

bool NMonkeyFormat::IsMatch(const NFileReader& file) const
{
    NSoundTags tags;
    const quint64 start = file.Peek(0, 3) == "ID3" ? tags.ReadStart(file) : 0;
    const bool isMatch = file.Peek(start, 4) == "MAC ";
    return isMatch;
}

NAudioContent NMonkeyFormat::ReadContent(const NFileReaderPtr& file) const
{
    constexpr quint32 MAX_FRAME_SIZE = 16 * 1024 * 1024;
    constexpr int LEVEL_STEP = 1000;
    constexpr quint64 MAX_TEXT_SIZE = 16 * 1024 * 1024;
    NAudioContent content;
    const quint64 start = content.tags.ReadStart(*file);
    const quint64 end = content.tags.ReadEnd(*file);
    const int version = NByteParser(file->ReadBlock(start + 4, 2)).ReadLe16();
    if(version < NMonkeyFrame::FIRST_VERSION)
    {
        ThrowUnsupported(QStringLiteral("Monkey's Audio %1").arg(version / 1000.0, 0, 'f', 2));
    }
    const NLayout layout = version >= NEW_VERSION ? ReadNewLayout(*file, start) : ReadOldLayout(*file, start);
    const NMonkeyFrame::NSettings& settings = layout.settings;
    const NSoundFormat& format = settings.format;
    const bool isKnown = (format.channels == 1 || format.channels == 2) && (format.bits == 8 || format.bits == 16 || format.bits == 24);
    const bool isKnownLevel = settings.level >= LEVEL_STEP && settings.level <= NMonkeyFrame::LAST_LEVEL && settings.level % LEVEL_STEP == 0;
    if(!isKnown || !isKnownLevel)
    {
        ThrowUnsupported(QStringLiteral("Monkey's Audio"));
    }
    if(format.rate == 0 || layout.frameSize == 0 || layout.frameSize > MAX_FRAME_SIZE || layout.lastFrameSize > layout.frameSize || layout.wavTailSize > end || layout.wavHead.size > MAX_TEXT_SIZE || layout.wavTailSize > MAX_TEXT_SIZE)
    {
        ThrowDamaged();
    }
    const quint64 framesEnd = end - layout.wavTailSize;
    std::vector<NFrame> frames = ReadFrames(*file, layout, start, std::max(framesEnd, layout.framesPos));
    std::vector<quint32> counts(frames.size(), layout.frameSize);
    counts.back() = layout.lastFrameSize;
    const quint64 total = quint64{ layout.frameSize } * (frames.size() - 1) + layout.lastFrameSize;
    const QByteArray wavHead = file->ReadBlock(layout.wavHead.offset, layout.wavHead.size);
    const bool isWav = wavHead.startsWith("RIFF");
    content.sound = NSound{ format, total, [file, settings, counts, frames = std::move(frames)]
                            {
                                NSourcePtr source = NSoundFiles::OpenBlocks(settings.format, counts, [file, settings, counts, frames](size_t index, NSampleSource::NSamples& out)
                                                                            {
                                                                                const NFrame& frame = frames[index];
                                                                                // The words can go on into the tags at the end.
                                                                                QByteArray data = file->Peek(frame.data.offset, static_cast<size_t>(std::min(frame.data.size, file->GetSize())));
                                                                                data.append((WORD_SIZE - data.size() % WORD_SIZE) % WORD_SIZE, '\0');
                                                                                NMonkeyFrame::Unpack(std::move(data), frame.skippedBits, settings, counts[index], out);
                                                                            });
                                return source;
                            },
                            0, isWav ? wavHead : QByteArray(), isWav ? file->ReadBlock(framesEnd, layout.wavTailSize) : QByteArray() };
    return content;
}

}
