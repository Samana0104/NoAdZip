#include "NHwpDocument.h"

#include "NByteParser.h"
#include "NDocumentFiles.h"
#include "NFileSource.h"
#include "NGamePack.h"
#include "NInflateDecoder.h"
#include "NNameDecoder.h"
#include "NProgramFile.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 FLAGS_OFFSET = 36;
constexpr quint16 INNER_FILE = 18;     // a record about a file inside
constexpr quint16 PARAGRAPH_TEXT = 67; // a record with the letters of a paragraph
constexpr quint16 CONTROL = 71;
constexpr quint16 EQUATION = 88;

}

NHwpDocument::NHwpDocument(const NCompoundStreams& streams, const QString& source)
    : streams(streams)
    , source(source)
{
    constexpr quint32 IS_PACKED = 1;
    constexpr quint32 HAS_PASSWORD = 2;
    constexpr quint32 IS_DISTRIBUTION = 4;
    const quint32 flags = NByteParser(streams.value(source + QStringLiteral("FileHeader"))->ReadBlock(FLAGS_OFFSET, sizeof(quint32))).ReadLe32();
    if(flags & HAS_PASSWORD)
    {
        ThrowUnsupported(QStringLiteral("HWP encryption"));
    }
    this->isDistribution = (flags & IS_DISTRIBUTION) != 0;
    this->isPacked = (flags & IS_PACKED) != 0;
    ReadPacking();
}

bool NHwpDocument::IsMatch(const NFileReader& header)
{
    const QByteArray magic = QByteArrayLiteral("HWP Document File");
    const bool isMatch = header.GetSize() >= FLAGS_OFFSET + sizeof(quint32) && header.Peek(0, static_cast<size_t>(magic.size())) == magic;
    return isMatch;
}

QByteArray NHwpDocument::Unpack(const NFileReaderPtr& stream, bool isPacked)
{
    if(!isPacked)
    {
        const QByteArray plain = NDocumentFiles::Read(*stream);
        return plain;
    }
    NInflateDecoder decoder(MakeInput(std::make_unique<NFileSource>(stream, 0, stream->GetSize())));
    const QByteArray data = NGamePack::ReadAll(decoder, NDocumentFiles::MAX_SIZE);
    return data;
}

std::vector<NHwpDocument::NRecord> NHwpDocument::Split(const QByteArray& data)
{
    constexpr quint32 KIND_MASK = 0x3FF;
    constexpr quint32 SIZE_SHIFT = 20; // The bits between are the depth.
    constexpr quint32 LONG_SIZE = 0xFFF;
    std::vector<NRecord> records;
    NByteParser parser(data);
    while(parser.GetLeft() >= sizeof(quint32))
    {
        const quint32 header = parser.ReadLe32();
        quint32 size = header >> SIZE_SHIFT;
        if(size == LONG_SIZE)
        {
            size = parser.ReadLe32();
        }
        records.push_back({ static_cast<quint16>(header & KIND_MASK), parser.ReadBytes(size) });
    }
    return records;
}

void NHwpDocument::ReadPacking()
{
    enum class NPacking : quint16
    {
        LIKE_DOCUMENT = 0,
        ALWAYS = 1,
        NEVER = 2
    };
    constexpr quint16 KIND_MASK = 0xF;
    constexpr quint16 LINK = 0; // to a file outside
    constexpr quint16 PACKING_MASK = 3;
    const NFileReaderPtr info = this->streams.value(this->source + QStringLiteral("DocInfo"));
    if(!info)
    {
        ThrowDamaged();
    }
    for(const NRecord& record : Split(Unpack(info, this->isPacked)))
    {
        if(record.kind != INNER_FILE)
        {
            continue;
        }
        NByteParser parser(record.data);
        const quint16 flags = parser.ReadLe16();
        const NPacking packing = static_cast<NPacking>(flags >> 4 & PACKING_MASK);
        if((flags & KIND_MASK) != LINK && packing != NPacking::LIKE_DOCUMENT)
        {
            this->packing[parser.ReadLe16()] = packing == NPacking::ALWAYS;
        }
    }
}

bool NHwpDocument::IsPacked(const QString& name) const
{
    // "BIN0001.png", with a hexadecimal number
    constexpr qsizetype NUMBER_START = 3;
    constexpr qsizetype NUMBER_SIZE = 4;
    const auto found = this->packing.find(name.mid(NUMBER_START, NUMBER_SIZE).toUInt(nullptr, 16));
    const bool result = found == this->packing.end() ? this->isPacked : found->second;
    return result;
}

QString NHwpDocument::ReadParagraph(const QByteArray& data)
{
    constexpr char16_t FIRST_PRINTABLE = 0x20;
    constexpr char16_t TAB = 9;
    constexpr char16_t LINE = 10;
    constexpr char16_t HYPHEN = 24;
    constexpr char16_t FIXED_SPACE = 30;
    constexpr char16_t NARROW_SPACE = 31;
    constexpr qsizetype CONTROL_SIZE = 8; // Most controls take the place of eight letters.
    static constexpr std::array<char16_t, 9> SHORT_CONTROLS{ 0, 10, 13, 24, 25, 26, 27, 30, 31 };
    const QString letters = NNameDecoder::DecodeUtf16(data);
    QString text;
    qsizetype index = 0;
    while(index < letters.size())
    {
        const char16_t letter = letters[index].unicode();
        const bool isControl = letter < FIRST_PRINTABLE;
        if(!isControl)
        {
            text += letters[index];
        }
        else if(letter == TAB)
        {
            text += QLatin1Char('\t');
        }
        else if(letter == LINE)
        {
            text += QLatin1Char('\n');
        }
        else if(letter == HYPHEN)
        {
            text += QLatin1Char('-');
        }
        else if(letter == FIXED_SPACE || letter == NARROW_SPACE)
        {
            text += QLatin1Char(' ');
        }
        const bool isLong = isControl && std::ranges::find(SHORT_CONTROLS, letter) == SHORT_CONTROLS.end();
        index += isLong ? CONTROL_SIZE : 1;
    }
    return text;
}

QString NHwpDocument::ReadControl(const NRecord& record)
{
    constexpr quint32 RUBY = 0x74647574;           // "tudt": a word and the small text at it
    constexpr quint32 JOINED_LETTERS = 0x74637073; // "tcps"
    if(record.kind != CONTROL && record.kind != EQUATION)
    {
        return {};
    }
    NByteParser parser(record.data);
    const auto readText = [&parser]
    {
        const quint16 count = parser.ReadLe16();
        const QString text = NNameDecoder::DecodeUtf16(parser.ReadBytes(quint64{ count } * sizeof(char16_t)));
        return text;
    };
    const quint32 kind = parser.ReadLe32(); // only flags for an equation
    QString text;
    if(record.kind == EQUATION || kind == JOINED_LETTERS)
    {
        text = readText();
    }
    else if(kind == RUBY)
    {
        text = readText();
        text += QStringLiteral(" (%1)").arg(readText());
    }
    return text;
}

void NHwpDocument::AddFiles(NPackedReader& reader, const QString& folder) const
{
    const QString files = this->source + QStringLiteral("BinData/");
    QString text;
    for(int section = 0; this->streams.contains(this->source + QStringLiteral("BodyText/Section%1").arg(section)); section++)
    {
        const NFileReaderPtr stream = this->streams.value(this->source + QStringLiteral("BodyText/Section%1").arg(section));
        for(const NRecord& record : Split(Unpack(stream, this->isPacked)))
        {
            if(record.kind == PARAGRAPH_TEXT)
            {
                text += ReadParagraph(record.data) + QLatin1Char('\n');
                continue;
            }
            const QString control = ReadControl(record);
            text += control.isEmpty() ? QString() : control + QLatin1Char('\n');
        }
    }
    NDocumentFiles::AddText(reader, folder + QStringLiteral("document.txt"), text);
    const NFileReaderPtr preview = this->streams.value(this->source + QStringLiteral("PrvText"));
    if(this->isDistribution)
    {
        NDocumentFiles::AddText(reader, folder + QStringLiteral("preview.txt"), preview ? NNameDecoder::DecodeUtf16(NDocumentFiles::Read(*preview)) : QString());
        reader.SetListError(NArchiveError(NArchiveErrorKind::UNSUPPORTED, QStringLiteral("HWP distribution document")));
    }

    for(const auto& [path, stream] : this->streams.asKeyValueRange())
    {
        const QString name = path.section(QLatin1Char('/'), -1);
        if(path.startsWith(files) && !name.endsWith(QLatin1StringView(".ole"), Qt::CaseInsensitive))
        {
            NGamePack::AddMade(reader, folder + QStringLiteral("images/") + name, NArchiveEntry::UNKNOWN_SIZE, [stream, isPacked = IsPacked(name)]
                               {
                                   const QByteArray data = Unpack(stream, isPacked);
                                   return data;
                               });
        }
    }

    const NFileReaderPtr script = this->streams.value(this->source + QStringLiteral("Scripts/DefaultJScript"));
    if(script && !this->isDistribution)
    {
        NByteParser parser(Unpack(script, this->isPacked));
        QString code;
        for(int part = 0; part < 2 && parser.GetLeft() >= sizeof(quint32); part++) // the declarations and the functions
        {
            const quint64 size = quint64{ parser.ReadLe32() } * 2;
            code += NNameDecoder::DecodeUtf16(parser.ReadBytes(std::min(size, parser.GetLeft())));
        }
        NDocumentFiles::AddText(reader, folder + QStringLiteral("macros/script.js"), code);
    }
}

QMap<QString, NFileReaderPtr> NHwpDocument::GetObjects() const
{
    QMap<QString, NFileReaderPtr> objects;
    for(const auto& [path, stream] : this->streams.asKeyValueRange())
    {
        const QString name = path.section(QLatin1Char('/'), -1);
        if(!path.startsWith(this->source + QStringLiteral("BinData/")) || !name.endsWith(QLatin1StringView(".ole"), Qt::CaseInsensitive))
        {
            continue;
        }
        QByteArray data = Unpack(stream, IsPacked(name));
        if(!NCompoundParser::IsMatch(*NDocumentFiles::Wrap(stream, data)))
        {
            data = data.sliced(std::min<qsizetype>(sizeof(quint32), data.size())); // the size of the object
        }
        objects.insert(name.chopped(4), NDocumentFiles::Wrap(stream, data));
    }
    return objects;
}

}
