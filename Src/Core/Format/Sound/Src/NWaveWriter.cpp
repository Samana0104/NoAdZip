#include "NWaveWriter.h"

#include "NByteBuilder.h"
#include "NPackField.h"
#include "NPcmSource.h"
#include "NSoundInput.h"
#include "NTagBuilder.h"

namespace NoAdZip
{

namespace
{

constexpr unsigned MAX_WHOLE_BITS = 32;

void Copy(NByteSource& source, NByteSink& sink)
{
    constexpr size_t BUFFER_SIZE = 1024 * 1024;
    std::vector<quint8> buffer(BUFFER_SIZE);
    for(size_t count = source.ReadFully(buffer.data(), buffer.size()); count > 0; count = source.ReadFully(buffer.data(), buffer.size()))
    {
        sink.Write(buffer.data(), count);
    }
}

// Writes the samples with the highest byte first, and with a sign.
void CopyBigEndian(const NSoundInput& sound, NByteSink& sink)
{
    const size_t sampleSize = sound.GetFormat().GetSampleSize();
    NPcmSource source(sound.Open(), { sampleSize, sampleSize > 1, sampleSize == 1, NPcmSource::NLaw::NONE });
    Copy(source, sink);
}

void WriteWav(const NSoundInput& sound, bool isLong, NFileWriter& out)
{
    constexpr quint32 LARGE = 0xFFFFFFFF; // the real size is in another place
    constexpr quint32 LARGE_PART_SIZE = 28;
    constexpr qsizetype START_SIZE = 12;
    constexpr quint64 PART_HEAD_SIZE = 8;
    constexpr quint64 LARGE_FILE_FIELD = 20;
    const quint64 size = sound.GetSize();
    QByteArray head = NSoundFiles::MakeWavHead(sound.GetFormat(), size);
    if(isLong && head.startsWith("RIFF"))
    {
        NByteBuilder start;
        start.AddBytes(QByteArrayLiteral("RF64"));
        start.AddLe(LARGE);
        start.AddBytes(QByteArrayLiteral("WAVEds64"));
        start.AddLe(LARGE_PART_SIZE);
        start.AddLe(quint64{ 0 }); // the size of the file, which is written last
        start.AddLe(size);
        start.AddLe(sound.GetCount());
        start.AddLe(quint32{ 0 });
        start.AddBytes(head.sliced(START_SIZE).chopped(sizeof(quint32)));
        start.AddLe(LARGE);
        head = QByteArray(reinterpret_cast<const char*>(start.GetBytes().data()), static_cast<qsizetype>(start.GetBytes().size()));
    }
    out.Write(head);
    Copy(*sound.Open(), out);
    const auto align = [&out]
    {
        out.Write(std::vector<quint8>(out.GetPos() % 2));
    };
    align();
    for(const auto& [name, content] : { std::pair("LIST", NTagBuilder::MakeWavTexts(sound.GetTags())), std::pair("id3 ", NTagBuilder::MakeId3(sound.GetTags())) })
    {
        if(!content.isEmpty())
        {
            NByteBuilder part;
            part.AddBytes(QByteArray(name));
            part.AddLe(static_cast<quint32>(content.size()));
            part.AddBytes(content);
            out.Write(part.GetBytes());
            align();
        }
    }
    NByteBuilder fileSize;
    if(head.startsWith("RF64"))
    {
        fileSize.AddLe(out.GetPos() - PART_HEAD_SIZE);
        out.WriteAt(LARGE_FILE_FIELD, fileSize.GetBytes());
    }
    else
    {
        fileSize.AddLe(NPackField::Fit<quint32>(out.GetPos() - PART_HEAD_SIZE));
        out.WriteAt(4, fileSize.GetBytes());
    }
}

// Long numbers instead of names with four letters, and all sizes with 64 bits
void WriteWave64(const NSoundInput& sound, NFileWriter& out)
{
    constexpr quint64 PART_HEAD_SIZE = 24;
    constexpr size_t ALIGNMENT = 8;
    constexpr qsizetype FORMAT_START = 20;
    const QByteArray partEnd = QByteArray::fromHex("f3acd3118cd100c04f8edb8a");
    const QByteArray head = NSoundFiles::MakeWavHead(sound.GetFormat(), 0); // RIFF, WAVE, "fmt ", and an empty "data"
    const QByteArray format = head.sliced(FORMAT_START).chopped(8);
    const QByteArray texts = NTagBuilder::MakeWavTexts(sound.GetTags());
    NByteBuilder start;
    const auto addHead = [&start](const QByteArray& id, quint64 size)
    {
        start.AddBytes(id);
        start.AddLe(PART_HEAD_SIZE + size);
    };
    addHead(QByteArray::fromHex("726966662e91cf11a5d628db04c10000"), 0); // The size of the file comes last.
    start.AddBytes("wave" + partEnd);
    addHead("fmt " + partEnd, static_cast<quint64>(format.size()));
    start.AddBytes(format);
    start.Pad(ALIGNMENT);
    if(!texts.isEmpty())
    {
        addHead(QByteArray::fromHex("6c6973742f91cf11a5d628db04c10000"), static_cast<quint64>(texts.size()));
        start.AddBytes(texts);
        start.Pad(ALIGNMENT);
    }
    addHead("data" + partEnd, sound.GetSize());
    out.Write(start.GetBytes());
    Copy(*sound.Open(), out);
    out.Write(std::vector<quint8>((0 - out.GetPos()) % ALIGNMENT));
    NByteBuilder fileSize;
    fileSize.AddLe(out.GetPos());
    out.WriteAt(16, fileSize.GetBytes());
}

// A floating point number of 80 bits
void AddRate(NByteBuilder& bytes, quint32 rate)
{
    constexpr int BIAS = 16383;
    constexpr int TOP_BIT = 63;
    const int exponent = std::bit_width(rate) - 1;
    bytes.AddBe(static_cast<quint16>(BIAS + exponent));
    bytes.AddBe(static_cast<quint64>(rate) << (TOP_BIT - exponent));
}

void WriteAiff(const NSoundInput& sound, bool isNew, NFileWriter& out)
{
    struct NText
    {
        const char* id;
        QLatin1StringView name;
    };
    static constexpr std::array TEXTS{ NText{ "NAME", QLatin1StringView("TITLE") }, NText{ "AUTH", QLatin1StringView("ARTIST") }, NText{ "(c) ", QLatin1StringView("COPYRIGHT") }, NText{ "ANNO", QLatin1StringView("COMMENT") } };
    constexpr quint64 PART_HEAD_SIZE = 8;
    const NSoundFormat& format = sound.GetFormat();
    NByteBuilder head;
    const auto addPart = [&head](const QByteArray& name, const QByteArray& content)
    {
        head.AddBytes(name);
        head.AddBe(NPackField::Fit<quint32>(static_cast<quint64>(content.size())));
        head.AddBytes(content);
        head.Pad(2);
    };
    const bool hasKind = isNew || format.isFloat;
    head.AddBytes(QByteArrayLiteral("FORM"));
    head.AddBe(quint32{ 0 }); // comes last
    head.AddBytes(hasKind ? QByteArrayLiteral("AIFC") : QByteArrayLiteral("AIFF"));
    if(hasKind)
    {
        addPart(QByteArrayLiteral("FVER"), QByteArray::fromHex("a2805140"));
    }
    NByteBuilder common;
    common.AddBe(static_cast<quint16>(format.channels));
    common.AddBe(NPackField::Fit<quint32>(sound.GetCount()));
    common.AddBe(static_cast<quint16>(format.bits));
    AddRate(common, format.rate);
    if(hasKind)
    {
        common.AddBytes(!format.isFloat ? QByteArrayLiteral("NONE") : format.bits > MAX_WHOLE_BITS ? QByteArrayLiteral("fl64")
                                                                                                   : QByteArrayLiteral("fl32"));
        common.AddBe(quint16{ 0 }); // a name, which is empty
    }
    addPart(QByteArrayLiteral("COMM"), QByteArray(reinterpret_cast<const char*>(common.GetBytes().data()), static_cast<qsizetype>(common.GetBytes().size())));
    for(const NText& text : TEXTS)
    {
        const QByteArray value = sound.GetTags().Get(text.name).toUtf8();
        if(!value.isEmpty())
        {
            addPart(text.id, value);
        }
    }
    const QByteArray tag = NTagBuilder::MakeId3(sound.GetTags());
    if(!tag.isEmpty())
    {
        addPart(QByteArrayLiteral("ID3 "), tag);
    }
    head.AddBytes(QByteArrayLiteral("SSND"));
    head.AddBe(NPackField::Fit<quint32>(sound.GetSize() + PART_HEAD_SIZE));
    head.AddBe(quint64{ 0 }); // no space before the samples
    out.Write(head.GetBytes());
    CopyBigEndian(sound, out);
    out.Write(std::vector<quint8>(out.GetPos() % 2));
    NByteBuilder fileSize;
    fileSize.AddBe(NPackField::Fit<quint32>(out.GetPos() - PART_HEAD_SIZE));
    out.WriteAt(4, fileSize.GetBytes());
}

void WriteSun(const NSoundInput& sound, NFileWriter& out)
{
    constexpr quint32 HEAD_SIZE = 24;
    constexpr quint32 FLOAT = 6;
    constexpr quint32 DOUBLE = 7;
    constexpr quint32 UNKNOWN_SIZE = 0xFFFFFFFF;
    constexpr size_t ALIGNMENT = 8;
    const NSoundFormat& format = sound.GetFormat();
    NByteBuilder text;
    text.AddBytes(sound.GetTags().Get(QStringLiteral("COMMENT")).toUtf8());
    text.AddU8(0);
    text.Pad(ALIGNMENT);
    NByteBuilder head;
    head.AddBytes(QByteArrayLiteral(".snd"));
    head.AddBe(static_cast<quint32>(HEAD_SIZE + text.GetBytes().size()));
    head.AddBe(static_cast<quint32>(std::min<quint64>(sound.GetSize(), UNKNOWN_SIZE)));
    head.AddBe(format.isFloat ? (format.bits > MAX_WHOLE_BITS ? DOUBLE : FLOAT) : format.GetSampleSize() + 1);
    head.AddBe(format.rate);
    head.AddBe(quint32{ format.channels });
    head.AddBytes(text.GetBytes());
    out.Write(head.GetBytes());
    CopyBigEndian(sound, out);
}

void WriteCaf(const NSoundInput& sound, NFileWriter& out)
{
    constexpr quint32 IS_FLOAT = 1;
    constexpr quint32 IS_LITTLE = 2;
    const NSoundFormat& format = sound.GetFormat();
    NByteBuilder head;
    head.AddBytes(QByteArrayLiteral("caff\0\1\0\0"));
    head.AddBytes(QByteArrayLiteral("desc"));
    head.AddBe(quint64{ 32 });
    head.AddBe(std::bit_cast<quint64>(static_cast<double>(format.rate)));
    head.AddBytes(QByteArrayLiteral("lpcm"));
    head.AddBe((format.isFloat ? IS_FLOAT : 0) | (format.GetSampleSize() > 1 ? IS_LITTLE : 0));
    head.AddBe(quint32{ format.GetFrameSize() });
    head.AddBe(quint32{ 1 }); // samples in a packet
    head.AddBe(quint32{ format.channels });
    head.AddBe(quint32{ format.bits });
    NByteBuilder texts;
    quint32 textCount = 0;
    for(const auto& [name, value] : sound.GetTags().GetTexts())
    {
        static const QMap<QString, QByteArray> NAMES{ { QStringLiteral("TRACKNUMBER"), "track number" }, { QStringLiteral("DATE"), "year" }, { QStringLiteral("COMMENT"), "comments" }, { QStringLiteral("ENCODER"), "encoding application" } };
        texts.AddBytes(NAMES.value(name, name.toLower().toUtf8()));
        texts.AddU8(0);
        texts.AddBytes(value.toUtf8());
        texts.AddU8(0);
        textCount++;
    }
    if(textCount > 0)
    {
        head.AddBytes(QByteArrayLiteral("info"));
        head.AddBe(static_cast<quint64>(sizeof(quint32) + texts.GetBytes().size()));
        head.AddBe(textCount);
        head.AddBytes(texts.GetBytes());
    }
    head.AddBytes(QByteArrayLiteral("data"));
    head.AddBe(sound.GetSize() + sizeof(quint32));
    head.AddBe(quint32{ 0 }); // how often it was changed
    out.Write(head.GetBytes());
    if(format.GetSampleSize() == 1)
    {
        CopyBigEndian(sound, out);
    }
    else
    {
        Copy(*sound.Open(), out);
    }
}

}

QStringList NWaveWriter::GetSuffixes() const
{
    return { QStringLiteral("wav"), QStringLiteral("rf64"), QStringLiteral("w64"), QStringLiteral("aiff"), QStringLiteral("aif"), QStringLiteral("aifc"), QStringLiteral("au"), QStringLiteral("snd"), QStringLiteral("caf") };
}

QList<NPackSlot> NWaveWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    const QList<NPackSlot> places = NSoundInput::GetSlots();
    return places;
}

void NWaveWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const NSoundInput sound(job, input);
    sound.NeedSamples();
    if(job.suffix == QLatin1StringView("w64"))
    {
        WriteWave64(sound, out);
    }
    else if(job.suffix.startsWith(QLatin1StringView("aif")))
    {
        WriteAiff(sound, job.suffix == QLatin1StringView("aifc"), out);
    }
    else if(job.suffix == QLatin1StringView("au") || job.suffix == QLatin1StringView("snd"))
    {
        WriteSun(sound, out);
    }
    else if(job.suffix == QLatin1StringView("caf"))
    {
        WriteCaf(sound, out);
    }
    else
    {
        WriteWav(sound, job.suffix == QLatin1StringView("rf64"), out);
    }
    sound.WriteCue(out);
}

}
