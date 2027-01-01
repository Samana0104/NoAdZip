#include "NRefsStore.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NByteParser.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 BOOT_SIZE = 512;
constexpr quint64 PAGE_HEADER_SIZE = 80;
constexpr quint64 PAGE_CLUSTERS_PLACE = 0x20;
constexpr quint64 MIN_PAGE_SIZE = 16384;
constexpr quint64 UNUSED = std::numeric_limits<quint64>::max();
constexpr int MAX_DEPTH = 16;

template <typename NUMBER>
[[nodiscard]] NUMBER Read(const QByteArray& data, quint64 position)
{
    const quint64 size = static_cast<quint64>(data.size());
    if(position > size || size - position < sizeof(NUMBER))
    {
        ThrowDamaged();
    }
    return qFromLittleEndian<NUMBER>(data.constData() + position);
}

[[nodiscard]] QByteArray Cut(const QByteArray& data, quint64 position, quint64 size)
{
    const quint64 all = static_cast<quint64>(data.size());
    if(position > all || size > all - position)
    {
        ThrowDamaged();
    }
    return data.sliced(static_cast<qsizetype>(position), static_cast<qsizetype>(size));
}

}

NRefsStore::NRefsStore(NFileReaderPtr newFile)
    : file(std::move(newFile))
{
    constexpr quint64 SECTOR_COUNT_PLACE = 24;
    constexpr quint64 VERSION_PLACE = 40;
    constexpr quint8 VERSION = 3;
    constexpr quint64 CHECKPOINT_LIST_PLACE = 0x70;
    constexpr quint64 CLOCK_PLACE = 0x60;
    constexpr quint64 MAX_CLUSTER_SIZE = 65536;
    constexpr size_t CHECKPOINT_COUNT = 2;
    const QByteArray boot = this->file->ReadBlock(0, BOOT_SIZE);
    const quint64 sectorSize = Read<quint32>(boot, SECTOR_COUNT_PLACE + 8);
    const quint64 clusterSectors = Read<quint32>(boot, SECTOR_COUNT_PLACE + 12);
    const quint8 version = Read<quint8>(boot, VERSION_PLACE);
    if(version != VERSION)
    {
        ThrowUnsupported(QStringLiteral("ReFS %1.%2").arg(version).arg(Read<quint8>(boot, VERSION_PLACE + 1)));
    }
    this->clusterSize = sectorSize * clusterSectors;
    if(sectorSize < BOOT_SIZE || sectorSize > MAX_CLUSTER_SIZE || this->clusterSize < sectorSize || this->clusterSize > MAX_CLUSTER_SIZE || !std::has_single_bit(this->clusterSize) || this->clusterSize < MIN_PAGE_SIZE / MAX_PARTS)
    {
        ThrowDamaged();
    }
    this->clusterCount = Read<quint64>(boot, SECTOR_COUNT_PLACE) / clusterSectors;
    this->partCount = static_cast<size_t>(std::max(MIN_PAGE_SIZE / this->clusterSize, quint64{ 1 }));

    const QByteArray super = ReadSuper();
    const quint64 list = Read<quint32>(super, CHECKPOINT_LIST_PLACE);
    std::array<std::pair<quint64, quint64>, CHECKPOINT_COUNT> checkpoints; // the time, and the cluster
    for(size_t index = 0; index < checkpoints.size(); index++)
    {
        const quint64 cluster = Read<quint64>(super, list + index * sizeof(quint64));
        const QByteArray bytes = cluster < this->clusterCount ? this->file->Peek(cluster * this->clusterSize + CLOCK_PLACE, sizeof(quint64)) : QByteArray();
        checkpoints[index] = { bytes.size() == sizeof(quint64) ? qFromLittleEndian<quint64>(bytes.constData()) : 0, cluster };
    }
    // If Windows stopped while it wrote the newer one, the older one is still good.
    std::ranges::sort(checkpoints, std::greater());
    try
    {
        ReadCheckpoint(checkpoints[0].second);
    }
    catch(const NArchiveError&)
    {
        ReadCheckpoint(checkpoints[1].second);
    }
}

bool NRefsStore::IsMatch(const NFileReader& file)
{
    constexpr quint64 NAME_PLACE = 3;
    const QByteArray name("ReFS\0\0\0\0\0\0\0\0\0FSRS", 17);
    const bool isMatch = file.Peek(NAME_PLACE, static_cast<size_t>(name.size())) == name;
    return isMatch;
}

const NFileReaderPtr& NRefsStore::GetFile() const
{
    return this->file;
}

quint64 NRefsStore::GetClusterSize() const
{
    return this->clusterSize;
}

QByteArray NRefsStore::ReadSuper() const
{
    constexpr quint64 PLACE = 30;
    for(const quint64 cluster : { PLACE, this->clusterCount - 2, this->clusterCount - 3 })
    {
        if(cluster < this->clusterCount && this->file->Peek(cluster * this->clusterSize, 4) == "SUPB")
        {
            QByteArray block = this->file->ReadBlock(cluster * this->clusterSize, this->clusterSize);
            return block;
        }
    }
    ThrowDamaged();
}

void NRefsStore::ReadCheckpoint(quint64 cluster)
{
    constexpr quint64 FLAGS_PLACE = 0x78;
    constexpr quint64 ROOT_COUNT_PLACE = 0x90;
    constexpr quint64 ROOT_LIST_PLACE = 0x94;
    constexpr quint32 HAS_LIST_PLACE = 0x0200;
    constexpr quint32 ROOT_COUNT = 13;
    constexpr quint64 OBJECTS = 0;
    constexpr quint64 OBJECTS_COPY = 5;
    constexpr quint64 CONTAINERS = 7;
    constexpr quint64 CONTAINERS_COPY = 8;
    if(cluster >= this->clusterCount)
    {
        ThrowDamaged();
    }
    const QByteArray block = this->file->ReadBlock(cluster * this->clusterSize, this->clusterSize);
    if(!block.startsWith("CHKP") || Read<quint32>(block, ROOT_COUNT_PLACE) < ROOT_COUNT)
    {
        ThrowDamaged();
    }
    const quint64 list = (Read<quint32>(block, FLAGS_PLACE) & HAS_LIST_PLACE) != 0 ? Read<quint32>(block, ROOT_LIST_PLACE) : ROOT_LIST_PLACE;
    const auto readRoot = [this, &block, list](quint64 index)
    {
        const NPage page = ReadPagePlace(block, Read<quint32>(block, list + index * sizeof(quint32)));
        return page;
    };
    try
    {
        ReadContainers(readRoot(CONTAINERS));
    }
    catch(const NArchiveError&)
    {
        ReadContainers(readRoot(CONTAINERS_COPY));
    }
    try
    {
        ReadObjects(readRoot(OBJECTS));
    }
    catch(const NArchiveError&)
    {
        ReadObjects(readRoot(OBJECTS_COPY));
    }
}

void NRefsStore::ReadContainers(const NPage& root)
{
    constexpr quint64 FLAGS_PLACE = 0x14;
    constexpr quint64 SIZE_PLACE = 0x18;
    constexpr quint64 RANGE_COUNT_PLACE = 0x4C;
    constexpr quint64 RANGE_SIZE = 16;
    constexpr quint32 IS_PACKED = 0x2 | 0x8 | 0x800;
    this->containers.clear();
    this->containerClusters = 0;
    const NHandler handler = [this](const NRow& row)
    {
        const quint64 clusters = Read<quint32>(row.value, SIZE_PLACE);
        if(!std::has_single_bit(clusters) || (this->containerClusters != 0 && clusters != this->containerClusters))
        {
            ThrowDamaged();
        }
        this->containerClusters = clusters;
        const quint32 flags = Read<quint32>(row.value, FLAGS_PLACE);
        const quint64 start = Read<quint64>(row.value, static_cast<quint64>(row.value.size()) - RANGE_SIZE);
        const bool isPlain = (flags & IS_PACKED) == 0 && Read<quint32>(row.value, RANGE_COUNT_PLACE) == 1;
        this->containers.insert(Read<quint64>(row.value, 0), { start, isPlain });
    };
    NWalk walk{ handler, false, {} };
    ReadTree(root, walk, 0);
    if(this->containers.isEmpty())
    {
        ThrowDamaged();
    }
}

void NRefsStore::ReadObjects(const NPage& root)
{
    constexpr quint64 OBJECT_PLACE = 8;
    constexpr quint64 CHANGE_PLACE = 0x18;
    constexpr quint64 PAGE_PLACE = 0x20;
    this->objects.clear();
    const NHandler handler = [this](const NRow& row)
    {
        const quint64 object = Read<quint64>(row.key, OBJECT_PLACE);
        const NObject found{ ReadPagePlace(row.value, PAGE_PLACE), Read<quint64>(row.value, CHANGE_PLACE) };
        const auto known = this->objects.constFind(object);
        if(known == this->objects.cend() || known->change <= found.change)
        {
            this->objects.insert(object, found);
        }
    };
    NWalk walk{ handler, true, {} };
    ReadTree(root, walk, 0);
}

void NRefsStore::ReadTable(quint64 object, const NHandler& handler) const
{
    const auto found = this->objects.constFind(object);
    if(found == this->objects.cend())
    {
        ThrowDamaged();
    }
    NWalk walk{ handler, true, {} };
    ReadTree(found->page, walk, 0);
}

void NRefsStore::ReadSmallTable(const QByteArray& value, const NHandler& handler) const
{
    NWalk walk{ handler, true, {} };
    ReadNode(value, FindNode(value, 0), {}, walk, 0);
}

QByteArray NRefsStore::ReadValue(const NPage& page, quint16 position) const
{
    const QByteArray block = ReadPage(page, true);
    NRow row = ReadRow(block, FindNode(block, PAGE_HEADER_SIZE), position);
    row.value.detach(); // does not keep the page
    return std::move(row.value);
}

NRefsStore::NPlace NRefsStore::FindCluster(quint64 cluster) const
{
    // One bit between the number of the container and the position in it is not used.
    const int shift = std::countr_zero(this->containerClusters) + 1;
    const quint64 number = cluster >> shift;
    const quint64 position = cluster & (this->containerClusters - 1);
    const auto container = this->containers.constFind(number);
    if(container == this->containers.cend())
    {
        ThrowDamaged();
    }
    if(!container->isPlain)
    {
        ThrowUnsupported(QStringLiteral("ReFS LZ4/ZSTD"));
    }
    if(container->cluster >= this->clusterCount)
    {
        ThrowDamaged();
    }
    NPlace place;
    place.offset = (container->cluster + position) * this->clusterSize;
    place.size = (this->containerClusters - position) * this->clusterSize;
    place.next = (number + 1) << shift;
    return place;
}

NRefsStore::NPage NRefsStore::ReadPagePlace(const QByteArray& data, quint64 position) const
{
    NPage page{};
    for(size_t index = 0; index < this->partCount; index++)
    {
        page[index] = Read<quint64>(data, position + index * sizeof(quint64));
    }
    return page;
}

QByteArray NRefsStore::ReadPage(const NPage& page, bool isMoved) const
{
    QByteArray block;
    for(size_t index = 0; index < this->partCount; index++)
    {
        const quint64 cluster = page[index];
        if(cluster == 0 || cluster == UNUSED || (!isMoved && cluster >= this->clusterCount))
        {
            ThrowDamaged();
        }
        block += this->file->ReadBlock(isMoved ? FindCluster(cluster).offset : cluster * this->clusterSize, this->clusterSize);
    }
    // A page knows its own place, so an old one is noticed.
    if(!block.startsWith("MSB+") || ReadPagePlace(block, PAGE_CLUSTERS_PLACE) != page)
    {
        ThrowDamaged();
    }
    return block;
}

void NRefsStore::ReadTree(const NPage& page, NWalk& walk, int depth) const
{
    if(depth > MAX_DEPTH || walk.pages.contains(page[0]))
    {
        ThrowDamaged();
    }
    walk.pages.insert(page[0]);
    const QByteArray block = ReadPage(page, walk.isMoved);
    // Only the first page describes the table, but all pages have the place of the node there.
    ReadNode(block, FindNode(block, PAGE_HEADER_SIZE), page, walk, depth);
}

void NRefsStore::ReadNode(const QByteArray& block, quint64 start, const NPage& page, NWalk& walk, int depth) const
{
    constexpr quint64 LEVEL_PLACE = 0x0C;
    constexpr quint64 LIST_PLACE = 0x10;
    constexpr quint64 COUNT_PLACE = 0x14;
    const quint8 level = Read<quint8>(block, start + LEVEL_PLACE);
    const quint64 list = start + Read<quint32>(block, start + LIST_PLACE);
    const quint32 count = Read<quint32>(block, start + COUNT_PLACE);
    for(quint32 index = 0; index < count; index++)
    {
        NRow row = ReadRow(block, start, Read<quint16>(block, list + quint64{ index } * sizeof(quint32)));
        if(level > 0)
        {
            ReadTree(ReadPagePlace(row.value, 0), walk, depth + 1);
        }
        else
        {
            row.page = page;
            walk.handler(row);
        }
    }
}

NRefsStore::NRow NRefsStore::ReadRow(const QByteArray& block, quint64 start, quint16 position)
{
    constexpr quint64 FLAGS_PLACE = 8;
    constexpr quint16 IS_SHORT = 0x40; // the row is also its value
    const quint64 place = start + position;
    NRow row;
    row.position = position;
    if((Read<quint16>(block, place + FLAGS_PLACE) & IS_SHORT) != 0)
    {
        row.value = Cut(block, place, Read<quint16>(block, place + 10));
    }
    else
    {
        row.key = Cut(block, place + Read<quint16>(block, place + 4), Read<quint16>(block, place + 6));
        row.value = Cut(block, place + Read<quint16>(block, place + 10), Read<quint32>(block, place + 12));
    }
    return row;
}

quint64 NRefsStore::FindNode(const QByteArray& block, quint64 table)
{
    return table + Read<quint32>(block, table);
}

}
