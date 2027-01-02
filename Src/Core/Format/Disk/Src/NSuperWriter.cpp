#include "NSuperWriter.h"

#include <QCryptographicHash>

#include "NByteBuilder.h"
#include "NDiskLayout.h"
#include "NPackField.h"
#include "NPackLayout.h"
#include "NSuperFormat.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 LIST_SIZE = 65536;
constexpr quint32 LIST_COUNT = 2; // for the two systems on a phone. Each one has a copy at the end.

QByteArray GetHash(const std::vector<quint8>& data)
{
    const QByteArray hash = QCryptographicHash::hash(QByteArrayView(data.data(), static_cast<qsizetype>(data.size())), QCryptographicHash::Sha256);
    return hash;
}

// A block with its own hash in it
std::vector<quint8> Seal(const NByteBuilder& block, size_t hashPos)
{
    NByteBuilder sealed = block;
    const QByteArray hash = GetHash(block.GetBytes());
    sealed.SetBytes(hashPos, std::span(reinterpret_cast<const quint8*>(hash.constData()), static_cast<size_t>(hash.size())));
    return sealed.GetBytes();
}

std::vector<quint8> MakePlace()
{
    constexpr quint32 SIZE = 52;
    constexpr quint32 BLOCK_SIZE = 4096;
    constexpr size_t HASH_POS = 8;
    NByteBuilder place;
    place.AddLe(NSuperFormat::PLACE_MAGIC);
    place.AddLe(SIZE);
    place.AddBytes(QByteArray(NSuperFormat::HASH_SIZE, '\0'));
    place.AddLe(LIST_SIZE);
    place.AddLe(LIST_COUNT);
    place.AddLe(BLOCK_SIZE);
    NByteBuilder sealed;
    sealed.AddBytes(Seal(place, HASH_POS));
    sealed.Pad(NSuperFormat::PLACE_SIZE);
    return sealed.GetBytes();
}

struct NPart
{
    QByteArray name;
    quint64 start = 0;
    quint64 size = 0;
};

std::vector<quint8> MakeList(const std::vector<NPart>& parts, quint64 dataStart, quint64 diskSize)
{
    constexpr quint16 MAJOR = 10;
    constexpr quint16 MINOR = 0;
    constexpr quint32 HEAD_SIZE = 128;
    constexpr size_t HEAD_HASH_POS = 12;
    constexpr quint32 READ_ONLY = 1;
    constexpr quint32 ALIGNMENT = 1024 * 1024;
    constexpr quint32 PARTITION_SIZE = 52;
    constexpr quint32 RANGE_SIZE = 24;
    constexpr quint32 GROUP_SIZE = 48;
    constexpr quint32 DEVICE_SIZE = 64;
    NByteBuilder tables;
    NByteBuilder ranges;
    quint32 rangeCount = 0;
    for(const NPart& part : parts)
    {
        const quint32 used = part.size > 0 ? 1 : 0;
        tables.AddBytes(NPackField::Pad(part.name, NSuperFormat::NAME_SIZE));
        tables.AddLe(READ_ONLY);
        tables.AddLe(rangeCount);
        tables.AddLe(used);
        tables.AddLe(quint32{ 0 }); // group
        rangeCount += used;
        if(used > 0)
        {
            ranges.AddLe(part.size / NSuperFormat::SECTOR_SIZE);
            ranges.AddLe(quint32{ 0 }); // data
            ranges.AddLe(part.start / NSuperFormat::SECTOR_SIZE);
            ranges.AddLe(quint32{ 0 }); // the first device
        }
    }
    const quint32 rangesPos = static_cast<quint32>(tables.GetBytes().size());
    tables.AddBytes(ranges.GetBytes());
    const quint32 groupPos = static_cast<quint32>(tables.GetBytes().size());
    tables.AddBytes(NPackField::Pad(QByteArrayLiteral("default"), NSuperFormat::NAME_SIZE));
    tables.AddLe(quint32{ 0 });
    tables.AddLe(quint64{ 0 }); // no limit
    const quint32 devicePos = static_cast<quint32>(tables.GetBytes().size());
    tables.AddLe(dataStart / NSuperFormat::SECTOR_SIZE);
    tables.AddLe(ALIGNMENT);
    tables.AddLe(quint32{ 0 });
    tables.AddLe(diskSize);
    tables.AddBytes(NPackField::Pad(QByteArrayLiteral("super"), NSuperFormat::NAME_SIZE));
    tables.AddLe(quint32{ 0 });

    NByteBuilder head;
    head.AddLe(NSuperFormat::LIST_MAGIC);
    head.AddLe(MAJOR);
    head.AddLe(MINOR);
    head.AddLe(HEAD_SIZE);
    head.AddBytes(QByteArray(NSuperFormat::HASH_SIZE, '\0'));
    head.AddLe(static_cast<quint32>(tables.GetBytes().size()));
    head.AddBytes(GetHash(tables.GetBytes()));
    const auto addTable = [&head](quint32 offset, quint32 count, quint32 itemSize)
    {
        head.AddLe(offset);
        head.AddLe(count);
        head.AddLe(itemSize);
    };
    addTable(0, static_cast<quint32>(parts.size()), PARTITION_SIZE);
    addTable(rangesPos, rangeCount, RANGE_SIZE);
    addTable(groupPos, 1, GROUP_SIZE);
    addTable(devicePos, 1, DEVICE_SIZE);
    NByteBuilder list;
    list.AddBytes(Seal(head, HEAD_HASH_POS));
    list.AddBytes(tables.GetBytes());
    if(list.GetBytes().size() > LIST_SIZE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    list.Pad(LIST_SIZE);
    return list.GetBytes();
}

}

QStringList NSuperWriter::GetSuffixes() const
{
    return { QStringLiteral("super") };
}

QList<NPackSlot> NSuperWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    return { { NPackSlot::MAIN, NSlotKind::FILES, { QStringLiteral("*.img") }, true, {}, {} }, { NDiskLayout::SIZE_SLOT, NSlotKind::ONE_TEXT, {}, false, {}, {} } };
}

bool NSuperWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NSuperWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr quint64 ALIGNMENT = 1024 * 1024;
    constexpr quint64 BLOCK_SIZE = 4096;
    constexpr quint64 LISTS_SIZE = quint64{ LIST_SIZE } * LIST_COUNT;
    const QList<NPackItem> files = job.GetFiles();
    NPackLayout disk;
    std::vector<NPart> parts;
    const quint64 dataStart = ALIGNMENT;
    quint64 end = dataStart;
    for(const NPackItem& file : files)
    {
        const QString name = file.path.section(QLatin1Char('/'), -1).chopped(QStringLiteral(".img").size());
        NPart part;
        part.name = name.toLatin1();
        part.start = end;
        part.size = (file.size + BLOCK_SIZE - 1) / BLOCK_SIZE * BLOCK_SIZE;
        if(part.name.size() > NSuperFormat::NAME_SIZE || QString::fromLatin1(part.name) != name)
        {
            ThrowUnsupported(file.path);
        }
        parts.push_back(part);
        end = (part.start + part.size + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
    }
    const quint64 diskSize = std::max(end + ALIGNMENT, NDiskLayout::ReadSize(job.values.value(NDiskLayout::SIZE_SLOT)) / BLOCK_SIZE * BLOCK_SIZE);
    const std::vector<quint8> place = MakePlace();
    const std::vector<quint8> list = MakeList(parts, dataStart, diskSize);
    disk.AddZeros(NSuperFormat::PLACE_OFFSET);
    disk.AddData(place);
    disk.AddData(place);
    for(quint32 index = 0; index < LIST_COUNT * 2; index++) // both lists and their copies
    {
        disk.AddData(list);
    }
    for(qsizetype index = 0; index < files.size(); index++)
    {
        disk.AddZeros(parts[static_cast<size_t>(index)].start - disk.GetSize());
        disk.AddFile(files[index]);
    }
    disk.AddZeros(diskSize - disk.GetSize());
    static_assert(NSuperFormat::PLACE_OFFSET + 2 * NSuperFormat::PLACE_SIZE + 2 * LISTS_SIZE <= ALIGNMENT);
    disk.Write(input, out);
}

}
