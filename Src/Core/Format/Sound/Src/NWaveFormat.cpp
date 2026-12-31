#include "NWaveFormat.h"

#include <QHash>
#include <QtEndian>

#include "NByteParser.h"
#include "NFileSource.h"
#include "NGamePack.h"
#include "NNameDecoder.h"

namespace NoAdZip
{

namespace
{

using NHead = NWaveFormat::NHead;
using NLaw = NPcmSource::NLaw;

constexpr quint64 MAX_PART_SIZE = 64ULL * 1024 * 1024; // of everything that is not sound
constexpr quint64 SHORT_HEAD_SIZE = 8;

// Wave64 has long numbers instead of names with four letters.
[[nodiscard]] bool IsWave64(const NFileReader& file)
{
    constexpr quint64 KIND_OFFSET = 24;
    static const QByteArray START = QByteArray::fromHex("726966662e91cf11a5d628db04c10000");
    static const QByteArray KIND = QByteArray::fromHex("77617665f3acd3118cd100c04f8edb8a");
    return file.Peek(0, static_cast<size_t>(START.size())) == START && file.Peek(KIND_OFFSET, static_cast<size_t>(KIND.size())) == KIND;
}

[[nodiscard]] bool IsWav(const NFileReader& file)
{
    const QByteArray start = file.Peek(0, 12);
    return (start.startsWith("RIFF") || start.startsWith("RF64") || start.startsWith("BW64")) && start.endsWith("WAVE");
}

[[nodiscard]] bool IsAiff(const NFileReader& file)
{
    const QByteArray start = file.Peek(0, 12);
    return start.startsWith("FORM") && (start.endsWith("AIFF") || start.endsWith("AIFC"));
}

void SetPlain(NHead& head, unsigned bits, bool isFloat)
{
    constexpr unsigned MAX_BITS = 32;
    constexpr unsigned MAX_FLOAT_BITS = 64;
    head.format.bits = bits;
    head.format.isFloat = isFloat;
    head.layout.sampleSize = head.format.GetSampleSize();
    head.isKnown = isFloat ? bits == MAX_BITS || bits == MAX_FLOAT_BITS : bits > 0 && bits <= MAX_BITS;
}

void SetLaw(NHead& head, NLaw law)
{
    constexpr unsigned EXPANDED_BITS = 16;
    head.format.bits = EXPANDED_BITS;
    head.layout.sampleSize = 1;
    head.layout.law = law;
    head.isKnown = true;
}

void ReadWavFormat(const QByteArray& data, NHead& head)
{
    constexpr quint16 WHOLE_NUMBERS = 1;
    constexpr quint16 FLOATS = 3;
    constexpr quint16 A_LAW = 6;
    constexpr quint16 MU_LAW = 7;
    constexpr quint16 LONG_FORMAT = 0xFFFE;
    constexpr quint64 LONG_SIZE = 40;
    NByteParser parser(data);
    quint16 kind = parser.ReadLe16();
    head.format.channels = parser.ReadLe16();
    head.format.rate = parser.ReadLe32();
    parser.Skip(sizeof(quint32)); // bytes in a second
    const quint16 frameSize = parser.ReadLe16();
    const quint16 storedBits = parser.ReadLe16();
    unsigned bits = storedBits;
    if(kind == LONG_FORMAT && static_cast<quint64>(data.size()) >= LONG_SIZE)
    {
        parser.Skip(sizeof(quint16));
        const quint16 usedBits = parser.ReadLe16();
        bits = usedBits == 0 || usedBits > storedBits ? bits : usedBits;
        head.format.speakers = parser.ReadLe32();
        kind = parser.ReadLe16();
    }
    head.codec = QStringLiteral("WAV 0x%1").arg(kind, 4, 16, QLatin1Char('0'));
    if(kind == A_LAW || kind == MU_LAW)
    {
        SetLaw(head, kind == A_LAW ? NLaw::A : NLaw::MU);
    }
    else if(kind == WHOLE_NUMBERS || kind == FLOATS)
    {
        SetPlain(head, bits, kind == FLOATS);
    }
    head.isKnown = head.isKnown && frameSize == head.layout.sampleSize * head.format.channels;
}

void ReadWavTexts(const QByteArray& data, NSoundTags& tags)
{
    static const QHash<QByteArray, QString> NAMES{ { "INAM", QStringLiteral("TITLE") }, { "IART", QStringLiteral("ARTIST") }, { "IPRD", QStringLiteral("ALBUM") }, { "ICRD", QStringLiteral("DATE") }, { "IGNR", QStringLiteral("GENRE") }, { "ICMT", QStringLiteral("COMMENT") }, { "ITRK", QStringLiteral("TRACKNUMBER") }, { "IPRT", QStringLiteral("TRACKNUMBER") }, { "ICOP", QStringLiteral("COPYRIGHT") }, { "ISFT", QStringLiteral("ENCODER") } };
    NByteParser parser(data);
    if(parser.ReadBytes(4) != "INFO")
    {
        return;
    }
    while(parser.GetLeft() >= SHORT_HEAD_SIZE)
    {
        const QByteArray name = parser.ReadBytes(4);
        const quint64 size = parser.ReadLe32();
        const QByteArray text = NGamePack::ReadName(parser, std::min(size, parser.GetLeft()));
        parser.Skip(std::min(size % 2, parser.GetLeft()));
        tags.Add(NAMES.value(name, QString::fromLatin1(name)), NNameDecoder::Decode(text));
    }
}

// The parts of WAV files, also of the ones with long names and sizes
void ReadWav(const NFileReader& file, NHead& head)
{
    constexpr quint32 LARGE = 0xFFFFFFFF; // the size is in another part
    constexpr quint64 LARGE_DATA_OFFSET = 8;
    constexpr quint64 LONG_HEAD_SIZE = 24;
    constexpr quint64 LONG_UNIT = 8;
    const bool isLong = IsWave64(file);
    const quint64 headSize = isLong ? LONG_HEAD_SIZE : SHORT_HEAD_SIZE;
    const quint64 fileSize = file.GetSize();
    head.isWav = !isLong;
    quint64 largeSize = 0;
    bool hasFormat = false;
    bool hasData = false;
    quint64 pos = isLong ? LONG_HEAD_SIZE + 16 : 12;
    while(pos + headSize <= fileSize)
    {
        const QByteArray start = file.Peek(pos, static_cast<size_t>(headSize));
        if(static_cast<quint64>(start.size()) < headSize)
        {
            break;
        }
        const QByteArray name = start.first(4);
        const quint64 left = fileSize - pos - headSize;
        quint64 size = isLong ? qFromLittleEndian<quint64>(start.constData() + 16) : qFromLittleEndian<quint32>(start.constData() + 4);
        size = isLong ? size - std::min(size, headSize) : size;
        pos += headSize;
        if(name == "data" && !hasData)
        {
            size = !isLong && size == LARGE && largeSize != 0 ? largeSize : size;
            // Programs that write to a pipe do not know the size.
            const bool isOpen = size > left || (size == 0 && left > 0 && !isLong);
            size = isOpen ? left : size;
            head.data = { pos, size };
            hasData = true;
        }
        else if(size > left)
        {
            break;
        }
        else if(size <= MAX_PART_SIZE && name == "fmt ")
        {
            ReadWavFormat(file.ReadBlock(pos, size), head);
            hasFormat = true;
        }
        else if(size <= MAX_PART_SIZE && name == "ds64")
        {
            NByteParser parser(file.ReadBlock(pos, size));
            parser.Skip(LARGE_DATA_OFFSET);
            largeSize = parser.ReadLe64();
        }
        else if(size <= MAX_PART_SIZE && (name == "LIST" || name == "list"))
        {
            ReadWavTexts(file.ReadBlock(pos, size), head.tags);
        }
        else if(size <= MAX_PART_SIZE && (name == "id3 " || name == "ID3 "))
        {
            head.tags.ReadId3(file.ReadBlock(pos, size));
        }
        const quint64 unit = isLong ? LONG_UNIT : 2;
        pos += size;
        pos += (unit - (isLong ? pos : size) % unit) % unit;
    }
    if(!hasFormat || !hasData)
    {
        ThrowDamaged();
    }
}

// The rate in AIFF files is a floating point number of 80 bits.
[[nodiscard]] quint32 ReadRate(NByteParser& parser)
{
    constexpr int BIAS = 16383;
    constexpr int TOP_BIT = 63;
    const int exponent = (parser.ReadBe16() & 0x7FFF) - BIAS;
    const quint64 digits = parser.ReadBe64();
    const bool isUsable = exponent >= 0 && exponent < 32;
    return isUsable ? static_cast<quint32>(digits >> (TOP_BIT - exponent)) : 0;
}

void ReadAiffFormat(const QByteArray& data, bool isNew, NHead& head)
{
    static const QHash<QByteArray, unsigned> FLOATS{ { "fl32", 32 }, { "FL32", 32 }, { "fl64", 64 }, { "FL64", 64 } };
    static const QHash<QByteArray, unsigned> SMALL_END{ { "sowt", 0 }, { "42ni", 24 }, { "23ni", 32 } };
    static const QHash<QByteArray, unsigned> PLAIN{ { "NONE", 0 }, { "twos", 0 }, { "in24", 24 }, { "in32", 32 } };
    constexpr unsigned BYTE_BITS = 8;
    NByteParser parser(data);
    head.format.channels = parser.ReadBe16();
    parser.Skip(sizeof(quint32)); // number of samples
    const unsigned bits = parser.ReadBe16();
    head.format.rate = ReadRate(parser);
    const QByteArray codec = isNew ? parser.ReadBytes(4) : QByteArray("NONE");
    head.codec = QStringLiteral("AIFF ") + QString::fromLatin1(codec);
    head.layout.isBigEndian = !SMALL_END.contains(codec);
    if(FLOATS.contains(codec))
    {
        SetPlain(head, FLOATS.value(codec), true);
    }
    else if(codec == "alaw" || codec == "ALAW" || codec == "ulaw" || codec == "ULAW")
    {
        SetLaw(head, codec.toLower() == "alaw" ? NLaw::A : NLaw::MU);
    }
    else if(PLAIN.contains(codec) || SMALL_END.contains(codec))
    {
        const unsigned fixedBits = PLAIN.value(codec, SMALL_END.value(codec));
        SetPlain(head, fixedBits == 0 ? bits : fixedBits, false);
        head.layout.hasOtherSign = head.layout.sampleSize * 8 == BYTE_BITS;
    }
    else if(codec == "raw ")
    {
        SetPlain(head, bits, false);
        head.layout.hasOtherSign = head.layout.sampleSize * 8 != BYTE_BITS;
    }
}

void ReadAiff(const NFileReader& file, NHead& head)
{
    static const QHash<QByteArray, QString> TEXTS{ { "NAME", QStringLiteral("TITLE") }, { "AUTH", QStringLiteral("ARTIST") }, { "(c) ", QStringLiteral("COPYRIGHT") }, { "ANNO", QStringLiteral("COMMENT") } };
    constexpr quint64 START_SIZE = 12;
    const bool isNew = file.Peek(0, START_SIZE).endsWith("AIFC");
    const quint64 fileSize = file.GetSize();
    bool hasFormat = false;
    bool hasData = false;
    quint64 pos = START_SIZE;
    while(pos + SHORT_HEAD_SIZE <= fileSize)
    {
        const QByteArray start = file.Peek(pos, SHORT_HEAD_SIZE);
        if(start.size() < static_cast<qsizetype>(SHORT_HEAD_SIZE))
        {
            break;
        }
        const QByteArray name = start.first(4);
        pos += SHORT_HEAD_SIZE;
        const quint64 left = fileSize - pos;
        const quint64 stored = qFromBigEndian<quint32>(start.constData() + 4);
        const quint64 size = std::min(stored, left);
        if(name == "SSND" && !hasData && size >= SHORT_HEAD_SIZE)
        {
            const quint64 skipped = qFromBigEndian<quint32>(file.ReadBlock(pos, sizeof(quint32)).constData()) + SHORT_HEAD_SIZE;
            head.data = { pos + std::min(skipped, size), size - std::min(skipped, size) };
            hasData = true;
        }
        else if(size <= MAX_PART_SIZE && name == "COMM")
        {
            ReadAiffFormat(file.ReadBlock(pos, size), isNew, head);
            hasFormat = true;
        }
        else if(size <= MAX_PART_SIZE && TEXTS.contains(name))
        {
            head.tags.Add(TEXTS.value(name), NNameDecoder::Decode(file.ReadBlock(pos, size)));
        }
        else if(size <= MAX_PART_SIZE && (name == "ID3 " || name == "id3 "))
        {
            head.tags.ReadId3(file.ReadBlock(pos, size));
        }
        pos += size + size % 2;
    }
    if(!hasFormat || !hasData)
    {
        ThrowDamaged();
    }
}

void ReadSun(const NFileReader& file, NHead& head)
{
    constexpr quint64 HEAD_SIZE = 24;
    constexpr quint32 MU_LAW = 1;
    constexpr quint32 MAX_PLAIN = 5; // 2 to 5: 8, 16, 24, and 32 bits
    constexpr quint32 FLOAT = 6;
    constexpr quint32 DOUBLE = 7;
    constexpr quint32 A_LAW = 27;
    NByteParser parser(file.ReadBlock(4, HEAD_SIZE - 4));
    const quint64 offset = parser.ReadBe32();
    const quint64 size = parser.ReadBe32();
    const quint32 kind = parser.ReadBe32();
    head.format.rate = parser.ReadBe32();
    head.format.channels = parser.ReadBe32();
    head.codec = QStringLiteral("AU %1").arg(kind);
    head.layout.isBigEndian = true;
    if(offset < HEAD_SIZE || offset > file.GetSize())
    {
        ThrowDamaged();
    }
    head.data = { offset, std::min(size, file.GetSize() - offset) }; // the largest size means that it is not known
    if(kind == MU_LAW || kind == A_LAW)
    {
        SetLaw(head, kind == MU_LAW ? NLaw::MU : NLaw::A);
    }
    else if(kind > MU_LAW && kind <= MAX_PLAIN)
    {
        SetPlain(head, (kind - MU_LAW) * 8, false);
        head.layout.hasOtherSign = head.layout.sampleSize == 1;
    }
    else if(kind == FLOAT || kind == DOUBLE)
    {
        SetPlain(head, kind == FLOAT ? 32 : 64, true);
    }
    const QByteArray text = file.ReadBlock(HEAD_SIZE, std::min(offset - HEAD_SIZE, MAX_PART_SIZE));
    head.tags.Add(QStringLiteral("COMMENT"), NNameDecoder::Decode(text.first(qstrnlen(text.constData(), text.size()))));
}

}

QStringList NWaveFormat::GetSuffixes() const
{
    return { QStringLiteral("wav"), QStringLiteral("rf64"), QStringLiteral("w64"), QStringLiteral("aiff"), QStringLiteral("aif"), QStringLiteral("aifc"), QStringLiteral("au"), QStringLiteral("snd") };
}

bool NWaveFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = IsWav(file) || IsWave64(file) || IsAiff(file) || file.Peek(0, 4) == ".snd";
    return isMatch;
}

NWaveFormat::NHead NWaveFormat::ReadHead(const NFileReader& file)
{
    NHead head;
    if(IsWav(file) || IsWave64(file))
    {
        ReadWav(file, head);
    }
    else if(IsAiff(file))
    {
        ReadAiff(file, head);
    }
    else if(file.Peek(0, 4) == ".snd")
    {
        ReadSun(file, head);
    }
    else
    {
        ThrowDamaged();
    }
    constexpr unsigned MAX_CHANNELS = 1024;
    head.isKnown = head.isKnown && head.format.rate != 0 && head.format.channels != 0 && head.format.channels <= MAX_CHANNELS;
    return head;
}

NAudioContent NWaveFormat::ReadContent(const NFileReaderPtr& file) const
{
    NHead head = ReadHead(*file);
    NAudioContent content;
    content.codec = head.codec;
    content.tags = std::move(head.tags);
    if(!head.isKnown)
    {
        return content;
    }
    const quint64 frameSize = head.layout.sampleSize * head.format.channels;
    const quint64 count = head.data.size / frameSize;
    const quint64 size = count * frameSize;
    const quint64 end = head.data.offset + size;
    NSound sound{ head.format, count, [file, layout = head.layout, start = head.data.offset, size]
                  {
                      NSourcePtr source = std::make_unique<NFileSource>(file, start, size);
                      if(!layout.IsUsual())
                      {
                          source = std::make_unique<NPcmSource>(std::move(source), layout);
                      }
                      return source;
                  },
                  0,
                  {},
                  {} };
    if(head.isWav && head.layout.IsUsual() && head.data.offset <= MAX_PART_SIZE && file->GetSize() - end <= MAX_PART_SIZE)
    {
        sound.head = file->ReadBlock(0, head.data.offset);
        sound.tail = file->ReadBlock(end, file->GetSize() - end);
    }
    content.sound = std::move(sound);
    return content;
}

}
