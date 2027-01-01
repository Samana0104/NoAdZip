#include "NCafFormat.h"

#include <QHash>
#include <QtEndian>

#include "NAlacSound.h"
#include "NByteParser.h"
#include "NFileSource.h"
#include "NGamePack.h"
#include "NMp4File.h"
#include "NPcmSource.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 FILE_HEAD_SIZE = 8;
constexpr quint64 PART_HEAD_SIZE = 12;
constexpr quint64 MAX_PART_SIZE = 256ULL * 1024 * 1024; // of everything that is not sound

struct NCafHead
{
    NSoundFormat format;
    QByteArray codec;
    quint32 flags = 0;
    quint32 packetSize = 0;  // 0 if each packet has its own
    quint32 packetCount = 0; // samples in a packet
    quint32 bits = 0;
    QByteArray setup;
    QByteArray packets;
    NExtent data;
};

void ReadHead(const NFileReader& file, NCafHead& head, NSoundTags& tags)
{
    constexpr quint64 DATA_HEAD_SIZE = 4; // the number of changes
    constexpr double MAX_RATE = 1e9;
    static const QHash<QString, QString> NAMES{ { QStringLiteral("track number"), QStringLiteral("TRACKNUMBER") }, { QStringLiteral("year"), QStringLiteral("DATE") }, { QStringLiteral("recorded date"), QStringLiteral("DATE") }, { QStringLiteral("comments"), QStringLiteral("COMMENT") }, { QStringLiteral("encoding application"), QStringLiteral("ENCODER") } };
    quint64 pos = FILE_HEAD_SIZE;
    bool hasFormat = false;
    bool hasData = false;
    while(pos + PART_HEAD_SIZE <= file.GetSize())
    {
        NByteParser start(file.ReadBlock(pos, PART_HEAD_SIZE));
        const QByteArray name = start.ReadBytes(4);
        const quint64 stored = start.ReadBe64();
        pos += PART_HEAD_SIZE;
        const quint64 size = std::min(stored, file.GetSize() - pos); // the data can go on until the end
        if(name == "data")
        {
            const quint64 skipped = std::min(size, DATA_HEAD_SIZE);
            head.data = { pos + skipped, size - skipped };
            hasData = true;
        }
        else if(size <= MAX_PART_SIZE && (name == "desc" || name == "kuki" || name == "pakt" || name == "info"))
        {
            const QByteArray data = file.ReadBlock(pos, size);
            NByteParser parser(data);
            if(name == "desc")
            {
                const double rate = std::bit_cast<double>(parser.ReadBe64());
                head.format.rate = rate >= 1 && rate <= MAX_RATE ? static_cast<quint32>(rate) : 0;
                head.codec = parser.ReadBytes(4);
                head.flags = parser.ReadBe32();
                head.packetSize = parser.ReadBe32();
                head.packetCount = parser.ReadBe32();
                head.format.channels = parser.ReadBe32();
                head.bits = parser.ReadBe32();
                hasFormat = true;
            }
            else if(name == "kuki")
            {
                head.setup = data;
            }
            else if(name == "pakt")
            {
                head.packets = data;
            }
            else
            {
                for(quint32 left = parser.ReadBe32(); left > 0 && parser.GetLeft() > 0; left--)
                {
                    const QString key = QString::fromUtf8(parser.ReadCString());
                    const QString value = QString::fromUtf8(parser.ReadCString());
                    tags.Add(NAMES.value(key, key), value);
                }
            }
        }
        pos += size;
    }
    if(!hasFormat || !hasData || head.format.rate == 0)
    {
        ThrowDamaged();
    }
}

// Seven bits in each byte, and the highest bit is set if there is another byte.
[[nodiscard]] quint64 ReadShortNumber(NByteParser& parser)
{
    constexpr quint8 MORE_FLAG = 0x80;
    quint64 value = 0;
    quint8 byte = MORE_FLAG;
    while((byte & MORE_FLAG) != 0)
    {
        byte = parser.ReadU8();
        value = value << 7 | (byte & 0x7F);
    }
    return value;
}

[[nodiscard]] NSound OpenAlac(const NFileReaderPtr& file, const NCafHead& head)
{
    // Some programs wrap the settings like QuickTime does.
    constexpr qsizetype WRAPPED_START = 24;
    const bool isWrapped = head.setup.mid(4, 4) == "frma";
    const NAlacBlock::NConfig config = NAlacBlock::ReadConfig(isWrapped ? head.setup.mid(WRAPPED_START) : head.setup);
    NByteParser parser(head.packets);
    const quint64 packetCount = parser.ReadBe64();
    quint64 left = parser.ReadBe64(); // samples
    left += parser.ReadBe32();        // ones that players skip
    static_cast<void>(parser.ReadBe32());
    NGamePack::CheckCount(packetCount, 1, parser.GetLeft());
    std::vector<quint32> counts;
    std::vector<NExtent> packets;
    quint64 pos = head.data.offset;
    const quint64 end = head.data.offset + head.data.size;
    for(quint64 index = 0; index < packetCount; index++)
    {
        const quint64 size = head.packetSize != 0 ? head.packetSize : ReadShortNumber(parser);
        if(size > end - pos)
        {
            ThrowDamaged();
        }
        const quint32 count = static_cast<quint32>(std::min<quint64>(left, config.frameCount));
        packets.push_back({ pos, size });
        counts.push_back(count);
        left -= count;
        pos += size;
    }
    const NSound sound = NAlacSound::Make(file, config, head.format.rate, std::move(counts), std::move(packets));
    return sound;
}

[[nodiscard]] std::optional<NSound> OpenPlain(const NFileReaderPtr& file, const NCafHead& head)
{
    constexpr quint32 FLOAT_FLAG = 1;
    constexpr quint32 LITTLE_FLAG = 2;
    constexpr unsigned MAX_CHANNELS = 1024;
    constexpr quint32 MAX_BITS = 64;
    constexpr quint32 MAX_WHOLE_BITS = 32;
    constexpr quint32 LAW_BITS = 16;
    using NLaw = NPcmSource::NLaw;
    NSoundFormat format = head.format;
    NPcmSource::NLayout layout;
    layout.law = head.codec == "ulaw" ? NLaw::MU : head.codec == "alaw" ? NLaw::A
                                                                        : NLaw::NONE;
    const bool isPlain = layout.law == NLaw::NONE;
    format.bits = isPlain ? head.bits : LAW_BITS;
    format.isFloat = isPlain && (head.flags & FLOAT_FLAG) != 0;
    if(format.channels == 0 || format.channels > MAX_CHANNELS || format.bits == 0 || format.bits > MAX_BITS || (!format.isFloat && format.bits > MAX_WHOLE_BITS))
    {
        return std::nullopt;
    }
    layout.sampleSize = isPlain ? format.GetSampleSize() : 1;
    layout.isBigEndian = (head.flags & LITTLE_FLAG) == 0;
    layout.hasOtherSign = isPlain && layout.sampleSize == 1;
    const quint64 frameSize = layout.sampleSize * format.channels;
    if(head.packetSize != frameSize)
    {
        return std::nullopt;
    }
    const quint64 count = head.data.size / frameSize;
    return NSound{ format, count, [file, layout, start = head.data.offset, size = count * frameSize]
                   {
                       NSourcePtr source = std::make_unique<NPcmSource>(std::make_unique<NFileSource>(file, start, size), layout);
                       return source;
                   },
                   0,
                   {},
                   {} };
}

}

QStringList NCafFormat::GetSuffixes() const
{
    return { QStringLiteral("caf") };
}

bool NCafFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = file.Peek(0, 6) == QByteArray("caff\0\1", 6) && file.Peek(FILE_HEAD_SIZE, 4) == "desc";
    return isMatch;
}

NAudioContent NCafFormat::ReadContent(const NFileReaderPtr& file) const
{
    NAudioContent content;
    NCafHead head;
    ReadHead(*file, head, content.tags);
    content.codec = QString::fromLatin1(head.codec);
    if(head.codec == "alac")
    {
        content.sound = OpenAlac(file, head);
    }
    else if(head.codec == "lpcm" || head.codec == "ulaw" || head.codec == "alaw")
    {
        content.sound = OpenPlain(file, head);
    }
    return content;
}

}
