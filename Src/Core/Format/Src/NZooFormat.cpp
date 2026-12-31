#include "NZooFormat.h"

#include "NByteParser.h"
#include "NChecksumSource.h"
#include "NFileSource.h"
#include "NLzhDecoder.h"
#include "NLzwDecoder.h"
#include "NNameDecoder.h"
#include "NPackedReader.h"
#include "NTimeDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 MAGIC = 0xFDC4A7DC;
constexpr quint64 MAGIC_POS = 20;
constexpr quint64 HEADER_SIZE = MAGIC_POS + 2 * sizeof(quint32);
constexpr quint64 ENTRY_SIZE = 51; // the part that every version has
constexpr quint64 SHORT_NAME_SIZE = 13;

enum class NZooMethod : quint8
{
    STORE = 0,
    LZW = 1,
    LZH = 2
};

struct NZooItem
{
    quint8 method = 0;
    quint32 next = 0;
    quint32 dataOffset = 0;
    quint32 time = 0;
    quint16 crc = 0;
    quint32 size = 0;
    quint32 packedSize = 0;
    bool isDeleted = false;
    QByteArray name;
};

// Returns nullopt at the end of the archive.
std::optional<NZooItem> ReadItem(const NFileReader& file, quint64 offset)
{
    NByteParser parser(file.ReadBlock(offset, ENTRY_SIZE));
    if(parser.ReadLe32() != MAGIC)
    {
        ThrowDamaged();
    }
    const quint8 entryType = parser.ReadU8();
    NZooItem item;
    item.method = parser.ReadU8();
    item.next = parser.ReadLe32();
    if(item.next == 0)
    {
        return std::nullopt;
    }
    item.dataOffset = parser.ReadLe32();
    const quint32 date = parser.ReadLe16();
    item.time = (date << 16) | parser.ReadLe16();
    item.crc = parser.ReadLe16();
    item.size = parser.ReadLe32();
    item.packedSize = parser.ReadLe32();
    parser.Skip(sizeof(quint16)); // version
    item.isDeleted = parser.ReadU8() != 0;
    parser.Skip(1 + sizeof(quint32) + sizeof(quint16)); // structure and comment
    item.name = parser.ReadBytes(SHORT_NAME_SIZE);
    item.name.truncate(std::max<qsizetype>(item.name.indexOf('\0'), 0));

    constexpr quint8 TYPE_WITH_NAMES = 2;
    if(entryType == TYPE_WITH_NAMES)
    {
        NByteParser sizeParser(file.ReadBlock(offset + ENTRY_SIZE, sizeof(quint16)));
        const quint16 extraSize = sizeParser.ReadLe16();
        constexpr quint64 EXTRA_OFFSET = 5; // time zone and checksum of the entry
        constexpr quint16 MIN_EXTRA_SIZE = 2;
        if(extraSize >= MIN_EXTRA_SIZE)
        {
            NByteParser extra(file.ReadBlock(offset + ENTRY_SIZE + EXTRA_OFFSET, extraSize));
            const quint8 nameSize = extra.ReadU8();
            const quint8 directorySize = extra.ReadU8();
            const auto trim = [](QByteArray text)
            {
                const qsizetype end = text.indexOf('\0');
                text.truncate(end < 0 ? text.size() : end);
                return text;
            };
            const QByteArray longName = trim(extra.ReadBytes(nameSize));
            const QByteArray directory = trim(extra.ReadBytes(directorySize));
            item.name = longName.isEmpty() ? item.name : longName;
            item.name = directory.isEmpty() ? item.name : directory + '/' + item.name;
        }
    }
    return item;
}

NSourcePtr OpenItem(const NFileReaderPtr& file, const NZooItem& item)
{
    constexpr unsigned WINDOW_BITS = 13;
    constexpr unsigned MAX_CODE_BITS = 13;
    NSourcePtr source = std::make_unique<NFileSource>(file, item.dataOffset, item.packedSize);
    switch(static_cast<NZooMethod>(item.method))
    {
    case NZooMethod::STORE:
        break;
    case NZooMethod::LZW:
        source = std::make_unique<NLzwDecoder>(MakeInput(std::move(source)), NLzwStyle{ MAX_CODE_BITS, true, true, false });
        break;
    case NZooMethod::LZH:
        source = std::make_unique<NLzhDecoder>(MakeInput(std::move(source)), WINDOW_BITS, item.size);
        break;
    default:
        ThrowUnsupported(QStringLiteral("ZOO %1").arg(item.method));
    }
    source = std::make_unique<NChecksumSource>(std::move(source), item.size, std::make_unique<NCrc16Checksum>(item.crc));
    return source;
}

}

QStringList NZooFormat::GetSuffixes() const
{
    return { QStringLiteral("zoo") };
}

bool NZooFormat::IsMatch(const NFileReader& file) const
{
    const QByteArray head = file.Peek(0, HEADER_SIZE);
    const bool isMatch = head.size() == static_cast<qsizetype>(HEADER_SIZE) && qFromLittleEndian<quint32>(head.constData() + MAGIC_POS) == MAGIC;
    return isMatch;
}

NArchiveReaderPtr NZooFormat::Open(const NFileReaderPtr& file) const
{
    auto reader = std::make_unique<NPackedReader>();
    NByteParser header(file->ReadBlock(0, HEADER_SIZE));
    header.Skip(MAGIC_POS + sizeof(quint32));
    quint64 offset = header.ReadLe32();
    try
    {
        while(const std::optional<NZooItem> item = ReadItem(*file, offset))
        {
            // Entries can be in any order, but only a damaged archive goes back.
            if(item->next <= offset)
            {
                ThrowDamaged();
            }
            offset = item->next;
            if(item->isDeleted)
            {
                continue;
            }
            NArchiveEntry entry;
            entry.path = NNameDecoder::Decode(item->name, 0, NNameDecoder::MS_DOS);
            entry.path.replace(QLatin1Char('\\'), QLatin1Char('/'));
            entry.size = item->size;
            entry.modified = NTimeDecoder::FromDos(item->time);
            reader->AddFile(std::move(entry), item->size, std::nullopt, [file, item = *item]
                            {
                                NSourcePtr source = OpenItem(file, item);
                                return source;
                            });
        }
    }
    catch(const NArchiveError& error)
    {
        if(reader->GetEntries().isEmpty() || error.GetKind() != NArchiveErrorKind::DAMAGED)
        {
            throw;
        }
        reader->SetListError(error);
    }
    return reader;
}

}
