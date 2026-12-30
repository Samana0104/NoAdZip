#include "NAmigaLzxFormat.h"

#include <QDate>
#include <QTime>

#include "NAmigaLzxDecoder.h"
#include "NByteParser.h"
#include "NCrc32.h"
#include "NFileSource.h"
#include "NNameDecoder.h"
#include "NPackedReader.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 FILE_HEADER_SIZE = 10;
constexpr quint64 ITEM_HEADER_SIZE = 31;
constexpr quint8 METHOD_STORE = 0;
constexpr quint8 METHOD_LZX = 2;

struct NLzxItem
{
    quint32 size = 0;
    quint32 packedSize = 0;
    quint8 method = 0;
    bool isMerged = false;
    QDateTime modified;
    quint32 crc = 0;
    QByteArray name;
    quint64 dataOffset = 0;
};

QDateTime DecodeTime(quint32 value)
{
    const int day = static_cast<int>(value >> 27);
    const int month = static_cast<int>((value >> 23) & 0x0F) + 1;
    int year = static_cast<int>((value >> 17) & 0x3F);
    // The program had several bugs around the year 2000, and all of them are part of the format now.
    if(year < 8)
    {
        year += 2034;
    }
    else if(year < 30)
    {
        year += 1970;
    }
    else if(year < 58)
    {
        year += 1976;
    }
    else
    {
        year += 1942;
    }
    const QTime time(static_cast<int>((value >> 12) & 0x1F), static_cast<int>((value >> 6) & 0x3F), static_cast<int>(value & 0x3F));
    return QDateTime(QDate(year, month, day), time);
}

// Returns nullopt at the end of the archive.
std::optional<NLzxItem> ReadItem(const NFileReader& file, quint64 offset)
{
    constexpr qsizetype CRC_POS = 26;
    const QByteArray fixedPart = file.Peek(offset, ITEM_HEADER_SIZE);
    if(fixedPart.isEmpty())
    {
        return std::nullopt;
    }
    NByteParser parser(fixedPart);
    parser.Skip(2);
    NLzxItem item;
    item.size = parser.ReadLe32();
    item.packedSize = parser.ReadLe32();
    parser.Skip(1);
    item.method = parser.ReadU8();
    item.isMerged = (parser.ReadU8() & 1) != 0;
    parser.Skip(1);
    const quint8 commentSize = parser.ReadU8();
    parser.Skip(3);
    item.modified = DecodeTime(parser.ReadBe32());
    item.crc = parser.ReadLe32();
    const quint32 headerCrc = parser.ReadLe32();
    const quint8 nameSize = parser.ReadU8();

    QByteArray header = file.ReadBlock(offset, ITEM_HEADER_SIZE + nameSize + commentSize);
    item.name = header.sliced(ITEM_HEADER_SIZE, nameSize);
    std::fill_n(header.begin() + CRC_POS, sizeof(quint32), '\0');
    if(NCrc32::Update(0, reinterpret_cast<const quint8*>(header.constData()), static_cast<size_t>(header.size())) != headerCrc)
    {
        ThrowDamaged();
    }
    item.dataOffset = offset + static_cast<quint64>(header.size());
    return item;
}

// Files can be packed together. Then only the last one has the data for all of them.
void AddGroup(NPackedReader& reader, const NFileReaderPtr& file, const std::vector<NLzxItem>& group)
{
    quint64 size = 0;
    for(const NLzxItem& item : group)
    {
        size += item.size;
    }
    const NLzxItem& last = group.back();
    reader.AddStream([file, size, method = last.method, dataOffset = last.dataOffset, packedSize = last.packedSize]
                     {
                         NSourcePtr source = std::make_unique<NFileSource>(file, dataOffset, packedSize);
                         if(method == METHOD_LZX)
                         {
                             source = std::make_unique<NAmigaLzxDecoder>(std::move(source), size);
                         }
                         else if(method != METHOD_STORE)
                         {
                             ThrowUnsupported(QStringLiteral("LZX %1").arg(method));
                         }
                         return source;
                     });
    quint64 offset = 0;
    for(const NLzxItem& item : group)
    {
        NArchiveEntry entry;
        entry.path = NNameDecoder::Decode(item.name);
        entry.size = item.size;
        entry.modified = item.modified;
        if(entry.path.endsWith(QLatin1Char('/')))
        {
            entry.isDirectory = true;
            reader.AddEntry(std::move(entry));
        }
        else
        {
            reader.AddFile(std::move(entry), NPackedFile{ offset, item.size, item.crc, {}, {} });
        }
        offset += item.size;
    }
}

}

QStringList NAmigaLzxFormat::GetSuffixes() const
{
    return { QStringLiteral("lzx") };
}

bool NAmigaLzxFormat::IsMatch(const NFileReader& file) const
{
    bool isMatch = false;
    if(file.Peek(0, 3) == QByteArrayView("LZX") && file.GetSize() > FILE_HEADER_SIZE + ITEM_HEADER_SIZE)
    {
        try
        {
            isMatch = ReadItem(file, FILE_HEADER_SIZE).has_value();
        }
        catch(const NArchiveError& error)
        {
            if(error.GetKind() != NArchiveErrorKind::DAMAGED)
            {
                throw;
            }
        }
    }
    return isMatch;
}

NArchiveReaderPtr NAmigaLzxFormat::Open(const NFileReaderPtr& file) const
{
    auto reader = std::make_unique<NPackedReader>();
    std::vector<NLzxItem> group;
    quint64 offset = FILE_HEADER_SIZE;
    try
    {
        while(const std::optional<NLzxItem> item = ReadItem(*file, offset))
        {
            offset = item->dataOffset + item->packedSize;
            group.push_back(*item);
            const bool isAlone = item->size == 0 && !item->isMerged && group.size() == 1;
            if(item->packedSize > 0 || isAlone)
            {
                AddGroup(*reader, file, group);
                group.clear();
            }
        }
        if(!group.empty())
        {
            ThrowDamaged(); // the last files have no data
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
