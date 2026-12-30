#include "NLzhFormat.h"

#include "NByteParser.h"
#include "NChecksumSource.h"
#include "NFileSource.h"
#include "NLzhDecoder.h"
#include "NLzhufDecoder.h"
#include "NNameDecoder.h"
#include "NPackedReader.h"
#include "NProgramFile.h"
#include "NTimeDecoder.h"
#include "NUnixMode.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 MIN_HEADER_SIZE = 21;
constexpr qsizetype METHOD_POS = 2;
constexpr qsizetype METHOD_SIZE = 5;
constexpr qsizetype LEVEL_POS = 20;
constexpr quint8 MAX_LEVEL = 3;
constexpr char16_t UNICODE_SEPARATOR = 0xFFFF;
constexpr quint64 MAX_HEADER_SIZE = 1024 * 1024;

struct NLzhHeader
{
    QByteArray method;
    quint64 packedSize = 0;
    quint64 size = 0;
    quint32 time = 0;
    quint8 level = 0;
    quint16 crc = 0;
    QByteArray name;
    QByteArray directory;
    QString unicodeName;
    QString unicodeDirectory;
    QDateTime modified; // from an extended header
    quint32 mode = 0;
    unsigned codePage = NNameDecoder::JAPANESE;
    quint64 dataOffset = 0;
};

bool IsHeader(const QByteArray& head)
{
    if(head.size() < static_cast<qsizetype>(MIN_HEADER_SIZE))
    {
        return false;
    }
    const QByteArray method = head.mid(METHOD_POS, METHOD_SIZE);
    const bool isMethod = method.startsWith("-l") && method.endsWith('-') && (method.at(2) == 'h' || method.at(2) == 'z');
    return isMethod && static_cast<quint8>(head.at(LEVEL_POS)) <= MAX_LEVEL;
}

void ReadExtension(NLzhHeader& header, quint8 kind, const QByteArray& data)
{
    constexpr quint8 KIND_NAME = 0x01;
    constexpr quint8 KIND_DIRECTORY = 0x02;
    constexpr quint8 KIND_FILE_TIMES = 0x41;
    constexpr quint8 KIND_LARGE_SIZES = 0x42;
    constexpr quint8 KIND_UNICODE_NAME = 0x44;
    constexpr quint8 KIND_UNICODE_DIRECTORY = 0x45;
    constexpr quint8 KIND_CODE_PAGE = 0x46;
    constexpr quint8 KIND_UNIX_MODE = 0x50;
    constexpr quint8 KIND_UNIX_TIME = 0x54;
    NByteParser parser(data);
    switch(kind)
    {
    case KIND_NAME:
        header.name = data;
        break;
    case KIND_DIRECTORY:
        header.directory = data;
        header.directory.replace('\xFF', '/');
        break;
    case KIND_FILE_TIMES:
        parser.Skip(sizeof(quint64));
        header.modified = NTimeDecoder::FromFileTime(parser.ReadLe64());
        break;
    case KIND_LARGE_SIZES:
        header.packedSize = parser.ReadLe64();
        header.size = parser.ReadLe64();
        break;
    case KIND_UNICODE_NAME:
        header.unicodeName = NNameDecoder::DecodeUtf16(data);
        break;
    case KIND_UNICODE_DIRECTORY:
        header.unicodeDirectory = NNameDecoder::DecodeUtf16(data);
        header.unicodeDirectory.replace(QChar(UNICODE_SEPARATOR), QLatin1Char('/'));
        break;
    case KIND_CODE_PAGE:
        header.codePage = parser.ReadLe32();
        break;
    case KIND_UNIX_MODE:
        header.mode = parser.ReadLe16();
        break;
    case KIND_UNIX_TIME:
        header.modified = NTimeDecoder::FromUnix(parser.ReadLe32());
        break;
    default:
        break;
    }
}

// Reads the chain of extended headers. Each one ends with the size of the next. Returns the size of all.
quint64 ReadExtensions(NLzhHeader& header, const NFileReader& file, quint64 offset, quint64 nextSize)
{
    const quint64 numberSize = header.level == MAX_LEVEL ? sizeof(quint32) : sizeof(quint16);
    quint64 total = 0;
    while(nextSize != 0)
    {
        if(nextSize <= numberSize || total + nextSize > MAX_HEADER_SIZE)
        {
            ThrowDamaged();
        }
        NByteParser parser(file.ReadBlock(offset + total, nextSize));
        const quint8 kind = parser.ReadU8();
        ReadExtension(header, kind, parser.ReadBytes(nextSize - numberSize - 1));
        total += nextSize;
        nextSize = header.level == MAX_LEVEL ? parser.ReadLe32() : parser.ReadLe16();
    }
    return total;
}

// Returns nullopt at the end of the archive.
std::optional<NLzhHeader> ReadHeader(const NFileReader& file, quint64 offset)
{
    const QByteArray head = file.Peek(offset, MIN_HEADER_SIZE);
    if(head.isEmpty() || head.at(0) == '\0')
    {
        // A header of level 2 may have a size whose low byte is zero.
        if(!IsHeader(head))
        {
            return std::nullopt;
        }
    }
    if(!IsHeader(head))
    {
        ThrowDamaged();
    }

    NLzhHeader header;
    NByteParser parser(head);
    const quint16 sizeField = parser.ReadLe16();
    header.method = parser.ReadBytes(METHOD_SIZE);
    header.packedSize = parser.ReadLe32();
    header.size = parser.ReadLe32();
    header.time = parser.ReadLe32();
    parser.Skip(1);
    header.level = parser.ReadU8();
    quint64 position = offset + MIN_HEADER_SIZE;
    if(header.level <= 1)
    {
        // The size counts neither itself nor the sum.
        const quint64 baseSize = (sizeField & 0xFF) + 2U;
        if(baseSize <= MIN_HEADER_SIZE)
        {
            ThrowDamaged();
        }
        NByteParser rest(file.ReadBlock(position, baseSize - MIN_HEADER_SIZE));
        header.name = rest.ReadBytes(rest.ReadU8());
        header.crc = rest.ReadLe16();
        header.dataOffset = offset + baseSize;
        if(header.level == 1)
        {
            rest.Seek(baseSize - MIN_HEADER_SIZE - sizeof(quint16));
            const quint64 extensionSize = ReadExtensions(header, file, offset + baseSize, rest.ReadLe16());
            header.dataOffset += extensionSize;
            if(extensionSize > header.packedSize)
            {
                ThrowDamaged();
            }
            header.packedSize -= extensionSize;
        }
        else if(rest.GetLeft() >= 12 && rest.ReadU8() == 'U')
        {
            rest.Skip(1);
            header.modified = NTimeDecoder::FromUnix(rest.ReadLe32());
            header.mode = rest.ReadLe16();
        }
    }
    else
    {
        const bool isLarge = header.level == MAX_LEVEL;
        NByteParser rest(file.ReadBlock(position, isLarge ? 11 : 5));
        header.crc = rest.ReadLe16();
        rest.Skip(1);
        const quint64 headerSize = isLarge ? rest.ReadLe32() : sizeField;
        const quint64 nextSize = isLarge ? rest.ReadLe32() : rest.ReadLe16();
        position += rest.GetPos();
        ReadExtensions(header, file, position, nextSize);
        header.dataOffset = offset + headerSize;
        header.modified = header.modified.isValid() ? header.modified : NTimeDecoder::FromUnix(header.time);
        if(header.dataOffset < position)
        {
            ThrowDamaged();
        }
    }
    if(!header.modified.isValid())
    {
        header.modified = NTimeDecoder::FromDos(header.time);
    }
    return header;
}

NSourcePtr OpenItem(const NFileReaderPtr& file, const NLzhHeader& header)
{
    auto packed = std::make_unique<NFileSource>(file, header.dataOffset, header.packedSize);
    NSourcePtr source;
    if(header.method == "-lh0-" || header.method == "-lz4-")
    {
        source = std::move(packed);
    }
    else
    {
        unsigned windowBits = 0;
        const char kind = header.method.startsWith("-lh") ? header.method.at(3) : '\0';
        switch(kind)
        {
        case '1':
            break;
        case '4':
            windowBits = 12;
            break;
        case '5':
            windowBits = 13;
            break;
        case '6':
            windowBits = 15;
            break;
        case '7':
            windowBits = 16;
            break;
        default:
            ThrowUnsupported(QStringLiteral("LHA %1").arg(QString::fromLatin1(header.method)));
        }
        if(kind == '1')
        {
            source = std::make_unique<NLzhufDecoder>(MakeInput(std::move(packed)), header.size);
        }
        else
        {
            source = std::make_unique<NLzhDecoder>(MakeInput(std::move(packed)), windowBits, header.size);
        }
    }
    return std::make_unique<NChecksumSource>(std::move(source), header.size, std::make_unique<NCrc16Checksum>(header.crc));
}

void AddItem(NPackedReader& reader, const NFileReaderPtr& file, const NLzhHeader& header)
{
    NArchiveEntry entry;
    const NUnixMode mode(header.mode);
    entry.isDirectory = header.method == "-lhd-";
    // The names use the system of the author, where a backslash can also be the second byte of a letter.
    QString path = header.unicodeName.isEmpty() ? NNameDecoder::Decode(header.name, header.codePage) : header.unicodeName;
    const QString directory = header.unicodeDirectory.isEmpty() ? NNameDecoder::Decode(header.directory, header.codePage) : header.unicodeDirectory;
    if(!directory.isEmpty())
    {
        path = directory + QLatin1Char('/') + path;
        path.replace(QLatin1StringView("//"), QLatin1StringView("/"));
    }
    path.replace(QLatin1Char('\\'), QLatin1Char('/'));
    // LHA for Unix stores a link as "name|target".
    const qsizetype separator = mode.IsSymLink() ? path.indexOf(QLatin1Char('|')) : -1;
    if(separator > 0)
    {
        entry.linkTarget = path.sliced(separator + 1);
        path.truncate(separator);
        entry.isDirectory = false;
    }
    entry.isDirectory = entry.isDirectory || path.endsWith(QLatin1Char('/')); // Amiga
    entry.path = path;
    entry.modified = header.modified;
    entry.size = static_cast<qint64>(header.size);
    entry.isExecutable = !entry.isDirectory && mode.IsExecutable();
    if(entry.isDirectory || !entry.linkTarget.isEmpty())
    {
        entry.size = 0;
        reader.AddEntry(std::move(entry));
    }
    else
    {
        reader.AddFile(std::move(entry), header.size, std::nullopt, [file, header]
                       {
                           NSourcePtr source = OpenItem(file, header);
                           return source;
                       });
    }
}

std::optional<quint64> FindStart(const NFileReader& file)
{
    std::optional<quint64> start;
    if(IsHeader(file.Peek(0, MIN_HEADER_SIZE)))
    {
        start = 0;
    }
    else
    {
        const std::optional<quint64> method = NProgramFile::FindArchive(file, QByteArrayLiteral("-lh"), [&file](quint64 offset)
                                                                        {
                                                                            return offset >= METHOD_POS && IsHeader(file.Peek(offset - METHOD_POS, MIN_HEADER_SIZE));
                                                                        });
        start = method ? std::optional(*method - METHOD_POS) : std::nullopt;
    }
    return start;
}

}

QStringList NLzhFormat::GetSuffixes() const
{
    return { QStringLiteral("lzh"), QStringLiteral("lha") };
}

bool NLzhFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = FindStart(file).has_value();
    return isMatch;
}

NArchiveReaderPtr NLzhFormat::Open(const NFileReaderPtr& file) const
{
    auto reader = std::make_unique<NPackedReader>();
    quint64 offset = FindStart(*file).value_or(0);
    try
    {
        std::optional<NLzhHeader> header = ReadHeader(*file, offset);
        while(header)
        {
            offset = header->dataOffset + header->packedSize;
            AddItem(*reader, file, *header);
            header = ReadHeader(*file, offset);
        }
    }
    catch(const NArchiveError& error)
    {
        const bool isUsable = !reader->GetEntries().isEmpty() && error.GetKind() == NArchiveErrorKind::DAMAGED;
        if(!isUsable)
        {
            throw;
        }
        reader->SetListError(error);
    }
    return reader;
}

}
