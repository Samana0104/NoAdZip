#include "NDiskLayout.h"

#include <QRegularExpression>
#include <QUuid>

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NCrc32.h"
#include "NFatLayout.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 SECTOR_SIZE = 512;
constexpr quint64 ALIGNMENT = 1024 * 1024; // where partitions start
constexpr quint32 GPT_ENTRY_COUNT = 128;
constexpr quint32 GPT_ENTRY_SIZE = 128;
constexpr quint64 GPT_SIZE = (1 + GPT_ENTRY_COUNT * GPT_ENTRY_SIZE / SECTOR_SIZE) * SECTOR_SIZE;

}

QList<NPackSlot> NDiskLayout::GetSlots()
{
    return { { NPackSlot::MAIN, NSlotKind::FILES, {}, true, {}, {} }, { SIZE_SLOT, NSlotKind::ONE_TEXT, {}, false, {}, {} } };
}

bool NDiskLayout::IsImage(const QList<NPackItem>& items)
{
    static const QStringList SUFFIXES{ QStringLiteral("img"), QStringLiteral("raw"), QStringLiteral("iso"), QStringLiteral("bin"), QStringLiteral("dd"), QStringLiteral("ima"), QStringLiteral("gcm"), QStringLiteral("wbfs") };
    const bool isImage = items.size() == 1 && !items.first().isDirectory && !items.first().IsLink() && SUFFIXES.contains(items.first().path.section(QLatin1Char('.'), -1).toLower());
    return isImage;
}

quint64 NDiskLayout::ReadSize(const QString& text)
{
    static const QRegularExpression pattern(QStringLiteral("^([0-9]{1,9})\\s*([MGT]?)B?$"), QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch match = pattern.match(text.trimmed());
    if(!match.hasMatch() && !text.trimmed().isEmpty())
    {
        ThrowUnsupported(text);
    }
    const QString unit = match.captured(2).toUpper();
    const int shift = unit == QLatin1StringView("T") ? 40 : unit == QLatin1StringView("G") ? 30
                                                                                           : 20;
    return match.captured(1).toULongLong() << shift;
}

std::vector<QList<NPackItem>> NDiskLayout::SplitPartitions(const QList<NPackItem>& items)
{
    static const QRegularExpression pattern(QStringLiteral("^partition-([0-9]{1,3})(\\.img)?(/.*)?$"));
    std::map<int, QList<NPackItem>> partitions;
    bool isSplit = !items.isEmpty();
    for(NPackItem item : items)
    {
        const QRegularExpressionMatch match = pattern.match(item.path);
        isSplit = isSplit && match.hasMatch();
        QList<NPackItem>& partition = partitions[match.captured(1).toInt()];
        item.path = match.hasCaptured(2) && !match.captured(2).isEmpty() ? item.path : match.captured(3).mid(1);
        if(!item.path.isEmpty())
        {
            partition.push_back(item);
        }
    }
    std::vector<QList<NPackItem>> result;
    for(const auto& [number, files] : partitions)
    {
        result.push_back(files);
    }
    return isSplit ? result : std::vector<QList<NPackItem>>{ items };
}

std::vector<quint8> NDiskLayout::MakeMbr(const std::vector<NPartition>& partitions, quint64 protectedSize)
{
    constexpr size_t SIGNATURE_POS = 440;
    constexpr quint8 KIND_PROTECTED = 0xEE;
    constexpr quint8 KIND_FAT16 = 0x0E;
    constexpr quint8 KIND_FAT32 = 0x0C;
    constexpr quint8 KIND_LINUX = 0x83;
    constexpr size_t MAX_PARTITIONS = 4;
    NByteBuilder sector;
    sector.AddBytes(std::vector<quint8>(SIGNATURE_POS));
    sector.AddLe(QUuid::createUuid().data1);
    sector.AddLe(quint16{ 0 });
    const auto addPartition = [&sector](quint8 kind, quint64 start, quint64 size)
    {
        constexpr quint8 FULL = 0xFF;
        constexpr quint8 LAST_HEAD = 0xFE;
        const quint64 count = std::min<quint64>(size / SECTOR_SIZE, std::numeric_limits<quint32>::max());
        if(start / SECTOR_SIZE > std::numeric_limits<quint32>::max())
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        sector.AddU8(0); // not for booting
        sector.AddBytes(std::vector<quint8>{ LAST_HEAD, FULL, FULL, kind, LAST_HEAD, FULL, FULL });
        sector.AddLe(static_cast<quint32>(start / SECTOR_SIZE));
        sector.AddLe(static_cast<quint32>(count));
    };
    if(protectedSize > 0)
    {
        addPartition(KIND_PROTECTED, SECTOR_SIZE, protectedSize - SECTOR_SIZE);
    }
    else
    {
        if(partitions.size() > MAX_PARTITIONS)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        for(const NPartition& partition : partitions)
        {
            addPartition(partition.isFat32 ? KIND_FAT32 : partition.isFat ? KIND_FAT16
                                                                          : KIND_LINUX,
                         partition.start, partition.layout.GetSize());
        }
    }
    sector.AddBytes(std::vector<quint8>(SECTOR_SIZE - 2 - sector.GetBytes().size()));
    sector.AddLe(quint16{ 0xAA55 });
    return sector.GetBytes();
}

std::vector<quint8> NDiskLayout::MakeGpt(const std::vector<NPartition>& partitions, quint64 diskSize, bool isBackup)
{
    constexpr quint32 VERSION = 0x00010000;
    constexpr quint32 HEADER_SIZE = 92;
    constexpr qsizetype NAME_LENGTH = 36;
    static const QUuid WINDOWS_DATA(QStringLiteral("{EBD0A0A2-B9E5-4433-87C0-68B6B72699C7}"));
    static const QUuid LINUX_DATA(QStringLiteral("{0FC63DAF-8483-4772-8E79-3D69D8477DE4}"));
    // Both tables have to be the same, so the numbers depend on the content only.
    static const QUuid NAMESPACE(QStringLiteral("{5B1D7A36-41C5-4C41-9E53-0A1D42C6F7E0}"));
    const auto addId = [](NByteBuilder& builder, const QUuid& id)
    {
        builder.AddLe(id.data1);
        builder.AddLe(id.data2);
        builder.AddLe(id.data3);
        builder.AddBytes(std::span<const quint8>(id.data4, sizeof(id.data4)));
    };
    NByteBuilder table;
    int number = 0;
    for(const NPartition& partition : partitions)
    {
        number++;
        addId(table, partition.isFat ? WINDOWS_DATA : LINUX_DATA);
        addId(table, QUuid::createUuidV5(NAMESPACE, QStringLiteral("%1 %2 %3").arg(number).arg(partition.start).arg(diskSize)));
        table.AddLe(partition.start / SECTOR_SIZE);
        table.AddLe((partition.start + partition.layout.GetSize()) / SECTOR_SIZE - 1);
        table.AddLe(quint64{ 0 });
        const QString name = QStringLiteral("partition-%1").arg(number);
        for(qsizetype index = 0; index < NAME_LENGTH; index++)
        {
            table.AddLe(static_cast<quint16>(index < name.size() ? name.at(index).unicode() : 0));
        }
    }
    table.AddBytes(std::vector<quint8>(size_t{ GPT_ENTRY_COUNT } * GPT_ENTRY_SIZE - table.GetBytes().size()));

    const quint64 sectorCount = diskSize / SECTOR_SIZE;
    const quint64 tableSectors = GPT_SIZE / SECTOR_SIZE - 1;
    const auto makeHeader = [&](quint32 crc)
    {
        NByteBuilder header;
        header.AddBytes(QByteArrayLiteral("EFI PART"));
        header.AddLe(VERSION);
        header.AddLe(HEADER_SIZE);
        header.AddLe(crc);
        header.AddLe(quint32{ 0 });
        header.AddLe(isBackup ? sectorCount - 1 : 1);
        header.AddLe(isBackup ? 1 : sectorCount - 1);
        header.AddLe(2 + tableSectors);               // the first sector for partitions
        header.AddLe(sectorCount - 2 - tableSectors); // and the last one
        addId(header, QUuid::createUuidV5(NAMESPACE, QStringLiteral("disk %1").arg(diskSize)));
        header.AddLe(isBackup ? sectorCount - 1 - tableSectors : 2);
        header.AddLe(GPT_ENTRY_COUNT);
        header.AddLe(GPT_ENTRY_SIZE);
        header.AddLe(NCrc32::Update(0, table.GetBytes().data(), table.GetBytes().size()));
        return header;
    };
    const std::vector<quint8> unchecked = makeHeader(0).GetBytes();
    NByteBuilder header = makeHeader(NCrc32::Update(0, unchecked.data(), unchecked.size()));
    header.Pad(SECTOR_SIZE);
    NByteBuilder both;
    both.AddBytes(isBackup ? table.GetBytes() : header.GetBytes());
    both.AddBytes(isBackup ? header.GetBytes() : table.GetBytes());
    return both.GetBytes();
}

NPackLayout NDiskLayout::Make(const NPackJob& job, NDiskTable table, bool canBeFloppy)
{
    const quint64 size = ReadSize(job.values.value(SIZE_SLOT)) / ALIGNMENT * ALIGNMENT;
    NPackLayout disk;
    if(IsImage(job.items) && !canBeFloppy)
    {
        disk.AddFile(job.items.first());
        disk.Align(SECTOR_SIZE);
        disk.AddZeros(size > disk.GetSize() ? size - disk.GetSize() : 0);
        return disk;
    }
    const std::vector<QList<NPackItem>> parts = SplitPartitions(job.items);
    const NDiskTable realTable = parts.size() > 1 && table == NDiskTable::NONE ? NDiskTable::MBR : table;
    if(realTable == NDiskTable::NONE)
    {
        const NFatLayout volume(parts.front(), { size, 0, canBeFloppy });
        disk = volume.GetLayout();
        return disk;
    }

    std::vector<NPartition> partitions;
    quint64 start = ALIGNMENT;
    for(const QList<NPackItem>& items : parts)
    {
        NPartition partition;
        partition.start = start;
        if(IsImage(items))
        {
            partition.layout.AddFile(items.first());
            partition.layout.Align(SECTOR_SIZE);
        }
        else
        {
            const quint64 overhead = start + ALIGNMENT;
            const NFatLayout volume(items, { parts.size() == 1 && size > overhead ? size - overhead : 0, start, false });
            partition.layout = volume.GetLayout();
            partition.isFat = true;
            partition.isFat32 = volume.IsFat32();
        }
        start = (start + partition.layout.GetSize() + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
        partitions.push_back(std::move(partition));
    }
    const quint64 diskSize = std::max(start + ALIGNMENT, size);
    const bool isGpt = realTable == NDiskTable::GPT;
    disk.AddData(MakeMbr(partitions, isGpt ? diskSize : 0));
    if(isGpt)
    {
        disk.AddData(MakeGpt(partitions, diskSize, false));
    }
    for(const NPartition& partition : partitions)
    {
        disk.AddZeros(partition.start - disk.GetSize());
        disk.AddLayout(partition.layout);
    }
    disk.AddZeros(diskSize - disk.GetSize() - (isGpt ? GPT_SIZE : 0));
    if(isGpt)
    {
        disk.AddData(MakeGpt(partitions, diskSize, true));
    }
    return disk;
}

}
