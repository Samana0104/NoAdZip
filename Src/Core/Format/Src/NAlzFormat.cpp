#include "NAlzFormat.h"

#include <QFile>

#include "NByteParser.h"
#include "NBzip2Decoder.h"
#include "NFileSource.h"
#include "NInflateDecoder.h"
#include "NNameDecoder.h"
#include "NPackedReader.h"
#include "NPasswordBytes.h"
#include "NTimeDecoder.h"
#include "NZipCryptoSource.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 ARCHIVE_HEADER_SIZE = 8;
constexpr quint64 VOLUME_HEAD_SIZE = 8;
constexpr quint64 VOLUME_TAIL_SIZE = 16;
constexpr quint64 ENCRYPTION_HEADER_SIZE = NZipCryptoSource::HEADER_SIZE;

constexpr quint32 MAGIC_ARCHIVE = 0x015A4C41; // "ALZ\x01"
constexpr quint32 MAGIC_FILE = 0x015A4C42;    // "BLZ\x01"
constexpr quint32 MAGIC_DIRECTORY = 0x015A4C43;
constexpr quint32 MAGIC_END = 0x025A4C43;
constexpr quint32 MAGIC_COMMENT = 0x015A4C45;

constexpr quint8 ATTRIBUTE_DIRECTORY = 0x10;
constexpr quint8 FLAG_ENCRYPTED = 0x01;
constexpr quint8 FLAG_DESCRIPTOR = 0x08;

enum class NAlzMethod : quint8
{
    STORE = 0,
    BZIP2 = 1,
    DEFLATE = 2
};

struct NAlzItem
{
    NAlzMethod method = NAlzMethod::STORE;
    bool isEncrypted = false;
    bool hasLateCrc = false; // the encryption uses the time for its check
    quint32 time = 0;
    quint64 offset = 0;
    quint64 packedSize = 0;
    quint64 size = 0;
    quint32 crc = 0;
};

// name.alz, name.a00 to name.a99, name.b00 and so on
QString GetVolumePath(const QString& base, int number)
{
    constexpr int NUMBERS_PER_LETTER = 100;
    const QChar letter(u'a' + number / NUMBERS_PER_LETTER);
    return QStringLiteral("%1%2%3").arg(base, letter).arg(number % NUMBERS_PER_LETTER, 2, 10, QLatin1Char('0'));
}

void AddVolumes(NFileReader& file)
{
    constexpr int MAX_VOLUMES = 2600;
    const QString path = file.GetPath();
    const QString base = path.left(path.lastIndexOf(QLatin1Char('.')) + 1);
    for(int number = 0; number < MAX_VOLUMES && !base.isEmpty(); number++)
    {
        const QString next = GetVolumePath(base, number);
        if(!QFile::exists(next))
        {
            break;
        }
        // Every volume but the last one ends with bytes that are not part of the archive.
        file.CutTail(VOLUME_TAIL_SIZE);
        file.AddPart(next, VOLUME_HEAD_SIZE);
    }
}

NSourcePtr Unpack(NSourcePtr source, const NAlzItem& item)
{
    switch(item.method)
    {
    case NAlzMethod::STORE:
        break;
    case NAlzMethod::BZIP2:
        source = std::make_unique<NBzip2Decoder>(MakeInput(std::move(source)), NBzip2Kind::ALZ);
        break;
    case NAlzMethod::DEFLATE:
        source = std::make_unique<NInflateDecoder>(MakeInput(std::move(source)));
        break;
    default:
        ThrowUnsupported(QStringLiteral("ALZ %1").arg(static_cast<int>(item.method)));
    }
    return source;
}

NSourcePtr OpenItem(const NFileReaderPtr& file, const NAlzItem& item)
{
    if(item.offset + item.packedSize > file->GetSize())
    {
        throw NArchiveError(NArchiveErrorKind::MISSING_VOLUME, QStringLiteral("alz"));
    }
    NSourcePtr source;
    if(item.isEncrypted)
    {
        const QByteArray header = file->ReadBlock(item.offset - ENCRYPTION_HEADER_SIZE, ENCRYPTION_HEADER_SIZE);
        const quint8 check = static_cast<quint8>(item.hasLateCrc ? item.time >> 8 : item.crc >> 24);
        source = NPasswordBytes::Try(file->GetPassword(), item.size, item.crc, [&](const QByteArray& password)
                                     {
                                         auto encrypted = std::make_unique<NFileSource>(file, item.offset, item.packedSize);
                                         NSourcePtr unpacked = Unpack(std::make_unique<NZipCryptoSource>(std::move(encrypted), password, header, check), item);
                                         return unpacked;
                                     });
    }
    else
    {
        source = Unpack(std::make_unique<NFileSource>(file, item.offset, item.packedSize), item);
    }
    return source;
}

quint64 ReadSize(NByteParser& parser, quint8 width)
{
    quint64 size = 0;
    switch(width)
    {
    case 1:
        size = parser.ReadU8();
        break;
    case 2:
        size = parser.ReadLe16();
        break;
    case 4:
        size = parser.ReadLe32();
        break;
    case 8:
        size = parser.ReadLe64();
        break;
    default:
        ThrowDamaged();
    }
    return size;
}

// Reads an entry whose magic number ends at offset. Returns the offset after its data.
quint64 ReadEntry(NPackedReader& reader, const NFileReaderPtr& file, quint64 offset)
{
    constexpr size_t MAX_HEADER_SIZE = 64 * 1024 + 64;
    NByteParser parser(file->Peek(offset, MAX_HEADER_SIZE));
    NArchiveEntry entry;
    NAlzItem item;
    const quint16 nameSize = parser.ReadLe16();
    const quint8 attributes = parser.ReadU8();
    item.time = parser.ReadLe32();
    entry.modified = NTimeDecoder::FromDos(item.time);
    const quint8 descriptor = parser.ReadU8();
    parser.Skip(1);
    const quint8 width = descriptor >> 4;
    if(width > 0)
    {
        item.method = static_cast<NAlzMethod>(parser.ReadU8());
        parser.Skip(1);
        item.crc = parser.ReadLe32();
        item.packedSize = ReadSize(parser, width);
        item.size = ReadSize(parser, width);
    }
    const QByteArray name = parser.ReadBytes(nameSize);
    item.isEncrypted = (descriptor & FLAG_ENCRYPTED) != 0;
    item.hasLateCrc = (descriptor & FLAG_DESCRIPTOR) != 0;
    entry.isEncrypted = item.isEncrypted;
    item.offset = offset + parser.GetPos() + (item.isEncrypted ? ENCRYPTION_HEADER_SIZE : 0);

    entry.path = NNameDecoder::Decode(name, NNameDecoder::KOREAN);
    entry.path.replace(QLatin1Char('\\'), QLatin1Char('/'));
    entry.isDirectory = (attributes & ATTRIBUTE_DIRECTORY) != 0;
    entry.size = static_cast<qint64>(item.size);
    if(entry.isDirectory || width == 0)
    {
        reader.AddEntry(std::move(entry));
    }
    else
    {
        reader.AddFile(std::move(entry), item.size, item.crc, [file, item]
                       {
                           NSourcePtr source = OpenItem(file, item);
                           return source;
                       });
    }
    return item.offset + item.packedSize;
}

}

QStringList NAlzFormat::GetSuffixes() const
{
    return { QStringLiteral("alz") };
}

bool NAlzFormat::IsMatch(const NFileReader& file) const
{
    return file.Peek(0, sizeof(quint32)) == "ALZ\x01";
}

NArchiveReaderPtr NAlzFormat::Open(const NFileReaderPtr& file) const
{
    auto reader = std::make_unique<NPackedReader>();
    AddVolumes(*file);
    quint64 offset = ARCHIVE_HEADER_SIZE;
    bool isFinished = false;
    while(!isFinished && offset + sizeof(quint32) <= file->GetSize())
    {
        NByteParser parser(file->ReadBlock(offset, sizeof(quint32)));
        offset += sizeof(quint32);
        switch(parser.ReadLe32())
        {
        case MAGIC_FILE:
            offset = ReadEntry(*reader, file, offset);
            break;
        case MAGIC_ARCHIVE:
            offset += ARCHIVE_HEADER_SIZE - sizeof(quint32);
            break;
        case MAGIC_DIRECTORY:
        case MAGIC_END:
        case MAGIC_COMMENT:
            isFinished = true; // nothing after the files is needed
            break;
        default:
            if(reader->GetEntries().isEmpty())
            {
                ThrowDamaged();
            }
            reader->SetListError(NArchiveError(NArchiveErrorKind::DAMAGED));
            isFinished = true;
            break;
        }
    }
    return reader;
}

}
