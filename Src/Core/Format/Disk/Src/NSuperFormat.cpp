#include "NSuperFormat.h"

#include "NDiskMap.h"
#include "NGamePack.h"

namespace NoAdZip
{

QStringList NSuperFormat::GetSuffixes() const
{
    return { QStringLiteral("super"), QStringLiteral("img") };
}

bool NSuperFormat::IsMatch(const NFileReader& file) const
{
    const QByteArray magic = file.Peek(PLACE_OFFSET, sizeof(quint32));
    const bool isMatch = magic.size() == sizeof(quint32) && NByteParser(magic).ReadLe32() == PLACE_MAGIC;
    return isMatch;
}

NArchiveReaderPtr NSuperFormat::Open(const NFileReaderPtr& file) const
{
    constexpr quint64 LISTS_OFFSET = PLACE_OFFSET + 2 * PLACE_SIZE;
    constexpr quint64 HEAD_SIZE = 128;
    constexpr quint64 PARTITION_SIZE = 52;
    constexpr quint64 RANGE_SIZE = 24;
    constexpr quint32 DATA = 0;
    constexpr quint32 ZEROS = 1;
    struct NTable
    {
        quint64 offset = 0;
        quint64 count = 0;
        quint64 itemSize = 0;
    };
    NByteParser head(file->ReadBlock(LISTS_OFFSET, HEAD_SIZE));
    if(head.ReadLe32() != LIST_MAGIC)
    {
        ThrowDamaged();
    }
    head.Skip(2 * sizeof(quint16)); // version
    const quint32 headSize = head.ReadLe32();
    head.Skip(static_cast<quint64>(HASH_SIZE));
    const quint32 tablesSize = head.ReadLe32();
    head.Skip(static_cast<quint64>(HASH_SIZE));
    const auto readTable = [&head]
    {
        NTable table;
        table.offset = head.ReadLe32();
        table.count = head.ReadLe32();
        table.itemSize = head.ReadLe32();
        return table;
    };
    const NTable partitions = readTable();
    const NTable ranges = readTable();
    if(partitions.itemSize < PARTITION_SIZE || ranges.itemSize < RANGE_SIZE || tablesSize > file->GetSize())
    {
        ThrowDamaged();
    }
    const QByteArray tables = file->ReadBlock(LISTS_OFFSET + headSize, tablesSize);
    NGamePack::CheckCount(partitions.count, partitions.itemSize, tablesSize);

    auto reader = std::make_unique<NPackedReader>();
    for(quint64 index = 0; index < partitions.count; index++)
    {
        NByteParser partition(tables);
        partition.Seek(partitions.offset + index * partitions.itemSize);
        const QString name = QString::fromLatin1(NGamePack::ReadName(partition, static_cast<quint64>(NAME_SIZE)));
        partition.Skip(sizeof(quint32)); // attributes
        const quint64 first = partition.ReadLe32();
        const quint64 count = partition.ReadLe32();
        if(first + count > ranges.count)
        {
            ThrowDamaged();
        }
        struct NRange
        {
            quint64 size = 0;
            quint32 kind = 0;
            quint64 offset = 0;
        };
        std::vector<NRange> parts;
        quint64 size = 0;
        for(quint64 number = first; number < first + count; number++)
        {
            NByteParser range(tables);
            range.Seek(ranges.offset + number * ranges.itemSize);
            NRange part;
            part.size = range.ReadLe64() * SECTOR_SIZE;
            part.kind = range.ReadLe32();
            part.offset = range.ReadLe64() * SECTOR_SIZE;
            const quint32 device = range.ReadLe32();
            if(device != 0 && part.kind == DATA)
            {
                throw NArchiveError(NArchiveErrorKind::MISSING_VOLUME, name); // old phones with the parts on several partitions
            }
            size += part.size;
            parts.push_back(part);
        }
        NDiskMap map(file, size);
        for(const NRange& part : parts)
        {
            if(part.kind == DATA)
            {
                map.AddData(part.offset, part.size);
            }
            else if(part.kind == ZEROS)
            {
                map.AddFill(part.size);
            }
            else
            {
                ThrowDamaged();
            }
        }
        if(size > 0)
        {
            NGamePack::AddStored(*reader, map.MakeDisk(), NGamePack::CleanPath(name + QStringLiteral(".img")), { 0, size });
        }
        else
        {
            NGamePack::AddText(*reader, NGamePack::CleanPath(name + QStringLiteral(".img")), QByteArray()); // the other half of a phone with two systems
        }
    }
    return reader;
}

}
