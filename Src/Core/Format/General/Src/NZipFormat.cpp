#include "NZipFormat.h"

#include <QRegularExpression>

#include "NByteParser.h"
#include "NBzip2Decoder.h"
#include "NCrc32.h"
#include "NFileSource.h"
#include "NImplodeDecoder.h"
#include "NInflateDecoder.h"
#include "NLzmaDecoder.h"
#include "NModelPackage.h"
#include "NNameDecoder.h"
#include "NOfficeFiles.h"
#include "NPackedReader.h"
#include "NPasswordBytes.h"
#include "NPpmd8Decoder.h"
#include "NReduceDecoder.h"
#include "NSaltedSource.h"
#include "NShrinkDecoder.h"
#include "NTimeDecoder.h"
#include "NUnixMode.h"
#include "NXzDecoder.h"
#include "NZipCryptoSource.h"
#include "NZstdDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 LOCAL_MAGIC = 0x04034B50;
constexpr quint32 CENTRAL_MAGIC = 0x02014B50;
constexpr quint32 END64_MAGIC = 0x06064B50;
constexpr quint32 END64_LOCATOR_MAGIC = 0x07064B50;

constexpr quint64 LOCAL_SIZE = 30;
constexpr quint64 CENTRAL_SIZE = 46;
constexpr quint64 END_SIZE = 22;
constexpr quint64 END64_SIZE = 56;
constexpr quint64 END64_LOCATOR_SIZE = 20;
constexpr quint64 MAX_COMMENT_SIZE = 0xFFFF;

constexpr quint16 FLAG_ENCRYPTED = 0x0001;
constexpr quint16 FLAG_END_MARKER = 0x0002;   // LZMA only
constexpr quint16 FLAG_LARGE_WINDOW = 0x0002; // Implode only
constexpr quint16 FLAG_LITERAL_CODE = 0x0004; // Implode only
constexpr quint16 FLAG_STRONG = 0x0040;       // encryption that only PKZIP has
constexpr quint16 FLAG_DESCRIPTOR = 0x0008;   // the sizes come after the data
constexpr quint16 FLAG_UTF8 = 0x0800;

constexpr quint16 EXTRA_ZIP64 = 0x0001;
constexpr quint16 EXTRA_NTFS = 0x000A;
constexpr quint16 EXTRA_UNIX_TIME = 0x5455;
constexpr quint16 EXTRA_UNICODE_PATH = 0x7075;
constexpr quint16 EXTRA_AES = 0x9901;

constexpr quint16 IN_ZIP64_16 = 0xFFFF; // the real value is in the ZIP64 record
constexpr quint32 IN_ZIP64_32 = 0xFFFFFFFF;

enum class NZipMethod : quint16
{
    STORE = 0,
    SHRINK = 1,
    REDUCE_1 = 2,
    REDUCE_2 = 3,
    REDUCE_3 = 4,
    REDUCE_4 = 5,
    IMPLODE = 6,
    DEFLATE = 8,
    DEFLATE64 = 9,
    BZIP2 = 12,
    LZMA = 14,
    ZSTD_OLD = 20,
    ZSTD = 93,
    XZ = 95,
    PPMD = 98,
    AES = 99 // the real method is in an extra field
};

// The systems that store the attributes of an entry in their own way
enum class NZipSystem : quint8
{
    DOS = 0,
    UNIX = 3,
    NTFS = 10,
    VFAT = 14,
    MACOS = 19
};

struct NZipItem
{
    QByteArray name;
    quint8 system = 0;
    quint16 flags = 0;
    quint16 method = 0;
    quint32 dosTime = 0;
    QDateTime modified; // from an extra field, more exact than dosTime
    quint32 crc = 0;
    quint64 packedSize = 0;
    quint64 size = 0;
    quint32 attributes = 0;
    quint64 offset = 0;       // of the local header
    qsizetype aesKeySize = 0; // in bytes, 0 for the old encryption
    bool hasCrc = true;
};

struct NZipDirectory
{
    quint64 offset = 0;
    quint64 size = 0;
    quint64 count = 0;
    quint16 lastDisk = 0;   // number of the last part, for split archives
    quint64 baseOffset = 0; // of the archive in the file. Programs that unpack themselves put code before it.
};

NSourcePtr Decrypt(const NFileReaderPtr& file, const NZipItem& item, quint64 offset, const QByteArray& password)
{
    if((item.flags & FLAG_STRONG) != 0)
    {
        ThrowUnsupported(QStringLiteral("PKZIP strong encryption"));
    }
    NSourcePtr source;
    if(item.aesKeySize > 0)
    {
        const quint64 saltSize = static_cast<quint64>(item.aesKeySize) / 2;
        const quint64 headSize = saltSize + NSaltedSource::CHECK_SIZE;
        if(item.packedSize < headSize + NSaltedSource::MAC_SIZE)
        {
            ThrowDamaged();
        }
        const quint64 size = item.packedSize - headSize - NSaltedSource::MAC_SIZE;
        NSaltedSource::NSettings settings;
        settings.keySize = item.aesKeySize;
        settings.salt = file->ReadBlock(offset, saltSize);
        settings.check = file->ReadBlock(offset + saltSize, NSaltedSource::CHECK_SIZE);
        settings.mac = file->ReadBlock(offset + headSize + size, NSaltedSource::MAC_SIZE);
        source = std::make_unique<NSaltedSource>(std::make_unique<NFileSource>(file, offset + headSize, size), size, password, settings);
    }
    else
    {
        constexpr quint64 HEADER_SIZE = NZipCryptoSource::HEADER_SIZE;
        if(item.packedSize < HEADER_SIZE)
        {
            ThrowDamaged();
        }
        // The CRC-32 is not known yet when a program writes the sizes after the data, so it uses the time.
        const quint8 check = static_cast<quint8>((item.flags & FLAG_DESCRIPTOR) != 0 ? item.dosTime >> 8 : item.crc >> 24);
        source = std::make_unique<NZipCryptoSource>(std::make_unique<NFileSource>(file, offset + HEADER_SIZE, item.packedSize - HEADER_SIZE), password, file->ReadBlock(offset, HEADER_SIZE), check);
    }
    return source;
}

NSourcePtr Unpack(NSourcePtr packed, const NZipItem& item)
{
    if(static_cast<NZipMethod>(item.method) == NZipMethod::STORE)
    {
        return packed;
    }

    const NInputPtr input = MakeInput(std::move(packed));
    NSourcePtr source;
    switch(static_cast<NZipMethod>(item.method))
    {
    case NZipMethod::SHRINK:
        source = std::make_unique<NShrinkDecoder>(input, item.size);
        break;
    case NZipMethod::REDUCE_1:
    case NZipMethod::REDUCE_2:
    case NZipMethod::REDUCE_3:
    case NZipMethod::REDUCE_4:
        source = std::make_unique<NReduceDecoder>(input, item.method - 1U, item.size);
        break;
    case NZipMethod::IMPLODE:
        source = std::make_unique<NImplodeDecoder>(input, (item.flags & FLAG_LARGE_WINDOW) != 0, (item.flags & FLAG_LITERAL_CODE) != 0, item.size);
        break;
    case NZipMethod::DEFLATE:
        source = std::make_unique<NInflateDecoder>(input);
        break;
    case NZipMethod::DEFLATE64:
        source = std::make_unique<NInflateDecoder>(input, NInflateKind::DEFLATE64);
        break;
    case NZipMethod::BZIP2:
        source = std::make_unique<NBzip2Decoder>(input);
        break;
    case NZipMethod::LZMA:
    {
        input->Skip(sizeof(quint16)); // version of the encoder
        const quint16 propsSize = input->ReadLe16();
        constexpr quint16 EXPECTED_SIZE = 5;
        if(propsSize != EXPECTED_SIZE)
        {
            ThrowDamaged();
        }
        const NLzmaProps props = NLzmaProps::FromByte(input->ReadU8());
        const quint32 dictionarySize = static_cast<quint32>(std::min<quint64>(input->ReadLe32(), item.size));
        const std::optional<quint64> size = (item.flags & FLAG_END_MARKER) != 0 ? std::nullopt : std::optional(item.size);
        source = std::make_unique<NLzmaDecoder>(input, props, dictionarySize, size);
        break;
    }
    case NZipMethod::ZSTD_OLD:
    case NZipMethod::ZSTD:
        source = std::make_unique<NZstdDecoder>(input);
        break;
    case NZipMethod::XZ:
        source = std::make_unique<NXzDecoder>(input);
        break;
    case NZipMethod::PPMD:
        source = std::make_unique<NPpmd8Decoder>(input, item.size);
        break;
    default:
        ThrowUnsupported(QStringLiteral("zip %1").arg(item.method));
    }
    return source;
}

NSourcePtr OpenItem(const NFileReaderPtr& file, const NZipItem& item)
{
    // The local header has its own name and extra fields, with sizes that can differ from the central directory.
    NByteParser header(file->ReadBlock(item.offset, LOCAL_SIZE));
    if(header.ReadLe32() != LOCAL_MAGIC)
    {
        ThrowDamaged();
    }
    header.Seek(LOCAL_SIZE - 2 * sizeof(quint16));
    const quint64 nameSize = header.ReadLe16();
    const quint64 extraSize = header.ReadLe16();
    const quint64 dataOffset = item.offset + LOCAL_SIZE + nameSize + extraSize;
    NSourcePtr source;
    if((item.flags & FLAG_ENCRYPTED) != 0)
    {
        source = NPasswordBytes::Try(file->GetPassword(), item.size, item.hasCrc ? std::optional(item.crc) : std::nullopt, [&](const QByteArray& password)
                                     {
                                         NSourcePtr unpacked = Unpack(Decrypt(file, item, dataOffset, password), item);
                                         return unpacked;
                                     });
    }
    else
    {
        source = Unpack(std::make_unique<NFileSource>(file, dataOffset, item.packedSize), item);
    }
    return source;
}

void ReadExtra(NZipItem& item, const QByteArray& extra, bool isLocal)
{
    NByteParser parser(extra);
    while(parser.GetLeft() >= 2 * sizeof(quint16))
    {
        const quint16 id = parser.ReadLe16();
        const quint16 size = parser.ReadLe16();
        if(size > parser.GetLeft())
        {
            break; // some programs write padding here
        }
        NByteParser field(parser.ReadBytes(size));
        if(id == EXTRA_ZIP64)
        {
            // Only the values that do not fit into the normal header are here.
            if(item.size == IN_ZIP64_32)
            {
                item.size = field.ReadLe64();
            }
            if(item.packedSize == IN_ZIP64_32)
            {
                item.packedSize = field.ReadLe64();
            }
            if(!isLocal && item.offset == IN_ZIP64_32)
            {
                item.offset = field.ReadLe64();
            }
        }
        else if(id == EXTRA_UNIX_TIME && size >= 5)
        {
            const bool hasTime = (field.ReadU8() & 1) != 0;
            if(hasTime)
            {
                item.modified = NTimeDecoder::FromUnix(static_cast<qint32>(field.ReadLe32()));
            }
        }
        else if(id == EXTRA_NTFS && size >= 16)
        {
            field.Skip(sizeof(quint32));
            if(field.ReadLe16() == 1 && field.ReadLe16() >= sizeof(quint64))
            {
                item.modified = NTimeDecoder::FromFileTime(field.ReadLe64());
            }
        }
        else if(id == EXTRA_AES && size >= 7 && static_cast<NZipMethod>(item.method) == NZipMethod::AES)
        {
            constexpr quint16 VERSION_WITHOUT_CRC = 2;
            item.hasCrc = field.ReadLe16() != VERSION_WITHOUT_CRC;
            field.Skip(sizeof(quint16)); // vendor
            item.aesKeySize = 8 * (std::clamp<int>(field.ReadU8(), 1, 3) + 1);
            item.method = field.ReadLe16();
        }
        else if(id == EXTRA_UNICODE_PATH && size > 5)
        {
            field.Skip(1);
            // The field is out of date if another program has renamed the entry.
            const quint32 nameCrc = field.ReadLe32();
            if(nameCrc == NCrc32::Update(0, reinterpret_cast<const quint8*>(item.name.constData()), static_cast<size_t>(item.name.size())))
            {
                item.name = field.ReadBytes(field.GetLeft());
                item.flags |= FLAG_UTF8;
            }
        }
    }
}

NArchiveEntry MakeEntry(const NZipItem& item, NDosTimeCache& times)
{
    constexpr quint32 DOS_DIRECTORY = 0x10;
    NArchiveEntry entry;
    entry.path = NNameDecoder::Decode(item.name, 0, NNameDecoder::MS_DOS);
    entry.size = static_cast<qint64>(item.size);
    entry.isEncrypted = (item.flags & FLAG_ENCRYPTED) != 0;
    entry.modified = item.modified.isValid() ? item.modified : times.Decode(item.dosTime);
    const NZipSystem system = static_cast<NZipSystem>(item.system);
    const bool isDos = system == NZipSystem::DOS || system == NZipSystem::NTFS || system == NZipSystem::VFAT;
    if(isDos)
    {
        entry.path.replace(QLatin1Char('\\'), QLatin1Char('/'));
    }
    entry.isDirectory = entry.path.endsWith(QLatin1Char('/')) || (isDos && (item.attributes & DOS_DIRECTORY) != 0 && item.size == 0);
    if(system == NZipSystem::UNIX || system == NZipSystem::MACOS)
    {
        const NUnixMode mode(item.attributes >> 16);
        entry.isDirectory = entry.isDirectory || mode.IsDirectory();
        entry.isExecutable = !entry.isDirectory && mode.IsExecutable();
        entry.isLinkData = mode.IsSymLink();
    }
    return entry;
}

void AddItem(NPackedReader& reader, const NFileReaderPtr& file, NZipItem item, NDosTimeCache& times)
{
    NArchiveEntry entry = MakeEntry(item, times);
    if(entry.isDirectory)
    {
        reader.AddEntry(std::move(entry));
    }
    else
    {
        const quint64 size = item.size;
        const std::optional<quint32> crc = item.hasCrc ? std::optional(item.crc) : std::nullopt;
        item.name.clear();
        reader.AddFile(std::move(entry), size, crc, [file, item = std::move(item)]
                       {
                           NSourcePtr source = OpenItem(file, item);
                           return source;
                       });
    }
}

std::optional<NZipDirectory> FindDirectory(const NFileReader& file)
{
    const quint64 fileSize = file.GetSize();
    if(fileSize < END_SIZE)
    {
        return std::nullopt;
    }
    const quint64 tailSize = std::min(fileSize, END_SIZE + MAX_COMMENT_SIZE);
    const quint64 tailStart = fileSize - tailSize;
    const QByteArray tail = file.Peek(tailStart, static_cast<size_t>(tailSize));
    // A comment comes after the end record, so search backwards.
    const QByteArrayView magic("PK\x05\x06");
    qsizetype pos = tail.lastIndexOf(magic, tail.size() - static_cast<qsizetype>(END_SIZE));
    for(; pos >= 0; pos = pos == 0 ? -1 : tail.lastIndexOf(magic, pos - 1))
    {
        NByteParser parser(tail.mid(pos, END_SIZE));
        parser.Skip(sizeof(quint32));
        NZipDirectory directory;
        directory.lastDisk = parser.ReadLe16();
        const quint16 firstDisk = parser.ReadLe16(); // where the directory starts
        parser.Skip(sizeof(quint16));
        directory.count = parser.ReadLe16();
        directory.size = parser.ReadLe32();
        directory.offset = parser.ReadLe32();
        quint64 directoryEnd = tailStart + static_cast<quint64>(pos);

        const bool isZip64 = directory.count == IN_ZIP64_16 || directory.size == IN_ZIP64_32 || directory.offset == IN_ZIP64_32;
        if(isZip64 && directoryEnd >= END64_LOCATOR_SIZE + END64_SIZE)
        {
            const quint64 locatorPos = directoryEnd - END64_LOCATOR_SIZE;
            NByteParser locator(file.ReadBlock(locatorPos, END64_LOCATOR_SIZE));
            if(locator.ReadLe32() == END64_LOCATOR_MAGIC)
            {
                locator.Skip(sizeof(quint32));
                quint64 end64Pos = locator.ReadLe64();
                if(end64Pos > locatorPos || file.Peek(end64Pos, sizeof(quint32)) != "PK\x06\x06")
                {
                    end64Pos = locatorPos - END64_SIZE; // something was put before the archive
                }
                NByteParser end64(file.ReadBlock(end64Pos, END64_SIZE));
                if(end64.ReadLe32() == END64_MAGIC)
                {
                    end64.Skip(28);
                    directory.count = end64.ReadLe64();
                    directory.size = end64.ReadLe64();
                    directory.offset = end64.ReadLe64();
                    directoryEnd = end64Pos;
                }
            }
        }
        if(directory.size > directoryEnd)
        {
            continue;
        }
        // The directory ends where the end record starts. That tells how much was put before the archive.
        const quint64 realOffset = directoryEnd - directory.size;
        const bool isEmpty = directory.count == 0;
        if(firstDisk != 0 && firstDisk < file.GetPartCount())
        {
            directory.offset += file.GetPartStart(firstDisk);
        }
        if(isEmpty || file.Peek(realOffset, sizeof(quint32)) == "PK\x01\x02")
        {
            directory.baseOffset = realOffset - directory.offset;
            directory.offset = realOffset;
            return directory;
        }
        if(file.Peek(directory.offset, sizeof(quint32)) == "PK\x01\x02")
        {
            return directory; // there is something between the directory and the end record
        }
    }
    return std::nullopt;
}

void ReadDirectory(NPackedReader& reader, const NFileReaderPtr& file, const NZipDirectory& directory)
{
    NDosTimeCache times;
    NByteParser parser(file->ReadBlock(directory.offset, directory.size));
    while(parser.GetLeft() >= CENTRAL_SIZE && parser.ReadLe32() == CENTRAL_MAGIC)
    {
        NZipItem item;
        parser.Skip(1);
        item.system = parser.ReadU8();
        parser.Skip(sizeof(quint16));
        item.flags = parser.ReadLe16();
        item.method = parser.ReadLe16();
        item.dosTime = parser.ReadLe32();
        item.crc = parser.ReadLe32();
        item.packedSize = parser.ReadLe32();
        item.size = parser.ReadLe32();
        const quint16 nameSize = parser.ReadLe16();
        const quint16 extraSize = parser.ReadLe16();
        const quint16 commentSize = parser.ReadLe16();
        const quint16 disk = parser.ReadLe16();
        parser.Skip(sizeof(quint16));
        item.attributes = parser.ReadLe32();
        item.offset = parser.ReadLe32();
        item.name = parser.ReadBytes(nameSize);
        ReadExtra(item, parser.ReadBytes(extraSize), false);
        parser.Skip(commentSize);
        item.offset += directory.baseOffset;
        if(directory.lastDisk != 0 && disk != 0)
        {
            item.offset += file->GetPartStart(disk);
        }
        AddItem(reader, file, std::move(item), times);
    }
}

// The parts of a split archive are name.z01, name.z02 ... name.zip. The list of entries is in the last one.
void JoinParts(NFileReader& file)
{
    static const QRegularExpression PART(QStringLiteral("\\.(z\\d\\d+|zip|zipx)$"), QRegularExpression::CaseInsensitiveOption);
    const QString path = file.GetPath();
    const QRegularExpressionMatch match = PART.match(path);
    if(!match.hasMatch() || file.GetPartCount() != 1)
    {
        return;
    }
    const QString base = path.first(match.capturedStart());
    const QString suffix = match.captured(1).toLower();
    const QString last = suffix.startsWith(QLatin1StringView("zip")) ? path : base + QStringLiteral(".zip");
    if(!QFile::exists(last))
    {
        throw NArchiveError(NArchiveErrorKind::MISSING_VOLUME, last.section(QLatin1Char('/'), -1));
    }
    const std::optional<NZipDirectory> directory = FindDirectory(NFileReader(last));
    if(!directory || directory->lastDisk == 0 || directory->lastDisk == IN_ZIP64_16)
    {
        return;
    }
    file.Clear();
    for(int number = 1; number <= directory->lastDisk; number++)
    {
        const QString part = base + QStringLiteral(".z%1").arg(number, 2, 10, QLatin1Char('0'));
        if(!QFile::exists(part))
        {
            throw NArchiveError(NArchiveErrorKind::MISSING_VOLUME, part.section(QLatin1Char('/'), -1));
        }
        file.AddPart(part);
    }
    file.AddPart(last);
}

// For archives that were cut off, so the central directory is missing
void ScanLocalHeaders(NPackedReader& reader, const NFileReaderPtr& file)
{
    NDosTimeCache times;
    quint64 offset = 0;
    if(file->Peek(0, sizeof(quint32)) == "PK\x07\x08")
    {
        offset += sizeof(quint32);
    }
    while(offset + LOCAL_SIZE <= file->GetSize())
    {
        NByteParser parser(file->ReadBlock(offset, LOCAL_SIZE));
        if(parser.ReadLe32() != LOCAL_MAGIC)
        {
            break;
        }
        NZipItem item;
        item.offset = offset;
        parser.Skip(sizeof(quint16));
        item.flags = parser.ReadLe16();
        item.method = parser.ReadLe16();
        item.dosTime = parser.ReadLe32();
        item.crc = parser.ReadLe32();
        item.packedSize = parser.ReadLe32();
        item.size = parser.ReadLe32();
        const quint16 nameSize = parser.ReadLe16();
        const quint16 extraSize = parser.ReadLe16();
        item.name = file->ReadBlock(offset + LOCAL_SIZE, nameSize);
        ReadExtra(item, file->ReadBlock(offset + LOCAL_SIZE + nameSize, extraSize), true);
        const quint64 dataStart = offset + LOCAL_SIZE + nameSize + extraSize;
        if((item.flags & FLAG_DESCRIPTOR) != 0 && item.packedSize == 0)
        {
            break; // no way to know where the next header is
        }
        if(item.packedSize > file->GetSize() - dataStart)
        {
            break;
        }
        offset = dataStart + item.packedSize;
        AddItem(reader, file, std::move(item), times);
    }
    reader.SetListError(NArchiveError(NArchiveErrorKind::DAMAGED));
}

}

QStringList NZipFormat::GetSuffixes() const
{
    const QString names = QStringLiteral("zip zipx jar war ear apk aar ipa xpi crx nupkg whl vsix appx msix docx docm xlsx xlsm pptx pptm odt ods odp epub cbz kmz 3mf pk3 pk4 dotx dotm xlsb xltx xltm xlam potx potm ppsx ppsm hwpx odg xps usdz zae");
    const QStringList suffixes = names.split(QLatin1Char(' '));
    return suffixes;
}

bool NZipFormat::IsMatch(const NFileReader& file) const
{
    // The archive can come after other data, such as a program that unpacks it.
    const QByteArray head = file.Peek(0, sizeof(quint32));
    const bool isMatch = head == "PK\x03\x04" || head == "PK\x05\x06" || head == "PK\x07\x08" || FindDirectory(file).has_value();
    return isMatch;
}

NArchiveReaderPtr NZipFormat::Open(const NFileReaderPtr& file) const
{
    JoinParts(*file);
    auto reader = std::make_unique<NPackedReader>();
    const std::optional<NZipDirectory> directory = FindDirectory(*file);
    if(directory)
    {
        ReadDirectory(*reader, file, *directory);
    }
    else
    {
        ScanLocalHeaders(*reader, file);
    }
    NOfficeFiles::AddPackageMacros(*reader, file);
    NModelPackage::AddMeshes(*reader, file);
    return reader;
}

}
