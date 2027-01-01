#include "NAceFormat.h"

#include <QRegularExpression>

#include "NAceCipherSource.h"
#include "NAceDecoder.h"
#include "NByteParser.h"
#include "NCrc32.h"
#include "NFileSource.h"
#include "NNameDecoder.h"
#include "NPackedReader.h"
#include "NPasswordBytes.h"
#include "NProgramFile.h"
#include "NTimeDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 PREFIX_SIZE = 4; // checksum and size
constexpr quint64 MAGIC_POS = 7;
constexpr quint16 MIN_HEADER_SIZE = 3;

constexpr quint16 FLAG_DATA = 0x0001; // data follows the header
constexpr quint16 FLAG_LARGE = 0x0004;
constexpr quint16 FLAG_CONTINUED = 0x1000; // the file started in the volume before
constexpr quint16 FLAG_VOLUME = 0x2000;    // the file goes on in the next volume
constexpr quint16 FLAG_ENCRYPTED = 0x4000;
constexpr quint16 FLAG_SOLID = 0x8000; // of the archive

enum class NAceType : quint8
{
    MAIN = 0,
    FILE = 1,
    LARGE_FILE = 3
};

struct NAceHeader
{
    quint8 type = 0;
    quint16 flags = 0;
    QByteArray data; // after the flags
    quint64 dataOffset = 0;
};

struct NAceItem
{
    std::vector<NExtent> extents; // one in each volume
    quint64 size = 0;
    quint32 time = 0;
    quint32 attributes = 0;
    quint32 crc = 0;
    quint8 method = 0;
    unsigned windowBits = 0;
    bool isEncrypted = false;
    QByteArray name;
};

struct NAceArchive
{
    std::vector<NAceItem> items;
    bool isSolid = false;
};

QByteArray GetMagic()
{
    return QByteArrayLiteral("**ACE**");
}

// Returns nullopt if there is no valid header.
std::optional<NAceHeader> TryHeader(const NFileReader& file, quint64 offset)
{
    std::optional<NAceHeader> result;
    const QByteArray prefix = file.Peek(offset, PREFIX_SIZE);
    if(prefix.size() == static_cast<qsizetype>(PREFIX_SIZE))
    {
        NByteParser parser(prefix);
        const quint16 checksum = parser.ReadLe16();
        const quint16 size = parser.ReadLe16();
        const QByteArray data = file.Peek(offset + PREFIX_SIZE, size);
        const quint32 crc = ~NCrc32::Update(0, reinterpret_cast<const quint8*>(data.constData()), static_cast<size_t>(data.size()));
        if(size >= MIN_HEADER_SIZE && data.size() == size && static_cast<quint16>(crc) == checksum)
        {
            NByteParser header(data);
            result.emplace();
            result->type = header.ReadU8();
            result->flags = header.ReadLe16();
            result->data = header.ReadBytes(header.GetLeft());
            result->dataOffset = offset + PREFIX_SIZE + size;
        }
    }
    return result;
}

bool IsMainHeader(const NFileReader& file, quint64 offset)
{
    const std::optional<NAceHeader> header = TryHeader(file, offset);
    return header && header->type == static_cast<quint8>(NAceType::MAIN) && header->data.startsWith(GetMagic());
}

std::optional<quint64> FindStart(const NFileReader& file)
{
    std::optional<quint64> start;
    if(IsMainHeader(file, 0))
    {
        start = 0;
    }
    else
    {
        const std::optional<quint64> magic = NProgramFile::FindArchive(file, GetMagic(), [&file](quint64 offset)
                                                                       {
                                                                           return offset >= MAGIC_POS && IsMainHeader(file, offset - MAGIC_POS);
                                                                       });
        start = magic ? std::optional(*magic - MAGIC_POS) : std::nullopt;
    }
    return start;
}

// Starts over with the first volume if the user opened another one.
void OpenFirstVolume(NFileReader& file)
{
    static const QRegularExpression PATTERN(QStringLiteral("\\.c\\d\\d$"), QRegularExpression::CaseInsensitiveOption);
    const QString path = file.GetPath();
    if(PATTERN.match(path).hasMatch())
    {
        const QString first = path.chopped(3) + QStringLiteral("ace");
        if(!QFile::exists(first))
        {
            throw NArchiveError(NArchiveErrorKind::MISSING_VOLUME, first.section(QLatin1Char('/'), -1));
        }
        file.Clear();
        file.AddPart(first);
    }
}

// Appends the next volume and returns where it starts.
quint64 AddVolume(NFileReader& file, int number)
{
    const QString path = file.GetPath();
    const QString next = path.first(path.lastIndexOf(QLatin1Char('.'))) + QStringLiteral(".c%1").arg(number, 2, 10, QLatin1Char('0'));
    if(!QFile::exists(next))
    {
        throw NArchiveError(NArchiveErrorKind::MISSING_VOLUME, next.section(QLatin1Char('/'), -1));
    }
    const quint64 offset = file.GetSize();
    file.AddPart(next);
    return offset;
}

// Returns where the next header starts.
quint64 ReadItem(const NAceHeader& header, std::vector<NAceItem>& items)
{
    constexpr quint16 WINDOW_MASK = 0x0F;
    constexpr unsigned MIN_WINDOW_BITS = 10;
    const bool isLarge = (header.flags & FLAG_LARGE) != 0;
    NByteParser parser(header.data);
    const quint64 packedSize = isLarge ? parser.ReadLe64() : parser.ReadLe32();
    NAceItem item;
    item.size = isLarge ? parser.ReadLe64() : parser.ReadLe32();
    item.time = parser.ReadLe32();
    item.attributes = parser.ReadLe32();
    item.crc = ~parser.ReadLe32();
    item.method = parser.ReadU8();
    parser.Skip(1); // quality
    item.windowBits = MIN_WINDOW_BITS + (parser.ReadLe16() & WINDOW_MASK);
    parser.Skip(sizeof(quint16));
    item.name = parser.ReadBytes(parser.ReadLe16());
    item.isEncrypted = (header.flags & FLAG_ENCRYPTED) != 0;
    if((header.flags & FLAG_CONTINUED) != 0)
    {
        if(items.empty() || items.back().name != item.name)
        {
            ThrowDamaged();
        }
        items.back().crc = item.crc; // only the last one is right
    }
    else
    {
        items.push_back(std::move(item));
    }
    items.back().extents.push_back({ header.dataOffset, packedSize });
    return header.dataOffset + packedSize;
}

quint64 SkipHeader(const NAceHeader& header)
{
    NByteParser parser(header.data);
    quint64 size = 0;
    if((header.flags & FLAG_DATA) != 0)
    {
        size = (header.flags & FLAG_LARGE) != 0 ? parser.ReadLe64() : parser.ReadLe32();
    }
    return header.dataOffset + size;
}

void ReadItems(NFileReader& file, NAceArchive& archive)
{
    quint64 offset = FindStart(file).value_or(0);
    int volume = 0;
    bool isContinued = true;
    while(isContinued)
    {
        isContinued = false;
        if(!IsMainHeader(file, offset))
        {
            ThrowDamaged();
        }
        const std::optional<NAceHeader> mainHeader = TryHeader(file, offset);
        archive.isSolid = archive.isSolid || (mainHeader->flags & FLAG_SOLID) != 0;
        offset = mainHeader->dataOffset;
        while(offset < file.GetSize())
        {
            const std::optional<NAceHeader> header = TryHeader(file, offset);
            if(!header)
            {
                ThrowDamaged();
            }
            if(header->type == static_cast<quint8>(NAceType::FILE) || header->type == static_cast<quint8>(NAceType::LARGE_FILE))
            {
                isContinued = (header->flags & FLAG_VOLUME) != 0;
                offset = ReadItem(*header, archive.items);
            }
            else
            {
                offset = SkipHeader(*header);
            }
        }
        if(offset > file.GetSize())
        {
            ThrowDamaged();
        }
        if(isContinued)
        {
            offset = AddVolume(file, volume);
            volume++;
        }
    }
}

NAceFile MakeFile(const NFileReaderPtr& file, const NAceItem& item)
{
    NAceFile result;
    result.method = static_cast<NAceMethod>(item.method);
    result.size = item.size;
    result.windowBits = item.windowBits;
    result.open = [file, extents = item.extents, isEncrypted = item.isEncrypted]
    {
        NSourcePtr source = std::make_unique<NFileSource>(file, extents);
        if(isEncrypted)
        {
            source = std::make_unique<NAceCipherSource>(std::move(source), NNameDecoder::Encode(file->GetPassword(), NNameDecoder::KOREAN).value_or(file->GetPassword().toUtf8()));
        }
        return source;
    };
    return result;
}

NArchiveEntry MakeEntry(const NAceItem& item)
{
    constexpr quint32 ATTRIBUTE_DIRECTORY = 0x10;
    NArchiveEntry entry;
    entry.path = NNameDecoder::Decode(item.name, 0, NNameDecoder::MS_DOS);
    entry.path.replace(QLatin1Char('\\'), QLatin1Char('/'));
    entry.modified = NTimeDecoder::FromDos(item.time);
    entry.isDirectory = (item.attributes & ATTRIBUTE_DIRECTORY) != 0;
    entry.isEncrypted = item.isEncrypted && !entry.isDirectory;
    entry.size = entry.isDirectory ? 0 : static_cast<qint64>(item.size);
    return entry;
}

void AddItems(NPackedReader& reader, const NFileReaderPtr& file, const NAceArchive& archive)
{
    std::vector<NAceFile> files;
    for(const NAceItem& item : archive.items)
    {
        NArchiveEntry entry = MakeEntry(item);
        if(!entry.isDirectory && item.method > static_cast<quint8>(NAceMethod::BLOCKED))
        {
            ThrowUnsupported(QStringLiteral("ACE %1").arg(item.method));
        }
        if(entry.isDirectory || item.size == 0)
        {
            reader.AddEntry(std::move(entry));
        }
        else if(archive.isSolid)
        {
            files.push_back(MakeFile(file, item));
        }
        else
        {
            reader.AddFile(std::move(entry), item.size, item.crc, [part = MakeFile(file, item)]
                           {
                               NSourcePtr source = std::make_unique<NAceDecoder>(std::vector{ part });
                               return source;
                           });
        }
    }
    if(files.empty())
    {
        return;
    }
    reader.AddStream([files]
                     {
                         NSourcePtr source = std::make_unique<NAceDecoder>(files);
                         return source;
                     });
    quint64 offset = 0;
    for(const NAceItem& item : archive.items)
    {
        NArchiveEntry entry = MakeEntry(item);
        if(!entry.isDirectory && item.size > 0)
        {
            reader.AddFile(std::move(entry), NPackedFile{ offset, item.size, item.crc, {}, {} });
            offset += item.size;
        }
    }
}

}

QStringList NAceFormat::GetSuffixes() const
{
    return { QStringLiteral("ace") };
}

bool NAceFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = FindStart(file).has_value();
    return isMatch;
}

NArchiveReaderPtr NAceFormat::Open(const NFileReaderPtr& file) const
{
    auto reader = std::make_unique<NPackedReader>();
    NAceArchive archive;
    OpenFirstVolume(*file);
    try
    {
        ReadItems(*file, archive);
    }
    catch(const NArchiveError& error)
    {
        const bool isUsable = !archive.items.empty() && (error.GetKind() == NArchiveErrorKind::DAMAGED || error.GetKind() == NArchiveErrorKind::MISSING_VOLUME);
        if(!isUsable)
        {
            throw;
        }
        reader->SetListError(error);
    }
    AddItems(*reader, file, archive);
    return reader;
}

}
