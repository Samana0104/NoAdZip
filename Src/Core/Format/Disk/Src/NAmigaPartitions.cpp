#include "NAmigaPartitions.h"

#include <QSet>

#include "NByteParser.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 SECTOR_SIZE = 512;
constexpr int MAX_PARTITIONS = 256;

void Add(std::vector<NDiskVolumes::NPartition>& parts, const quint64 offset, const quint64 size, const NFileReader& disk)
{
    if(size > 0 && offset < disk.GetSize())
    {
        parts.push_back({ static_cast<int>(parts.size()) + 1, offset, std::min(size, disk.GetSize() - offset) });
    }
}

}

std::vector<NDiskVolumes::NPartition> NAmigaPartitions::Read(const NFileReader& disk)
{
    constexpr quint64 MAX_START = 16; // The list starts in one of these blocks.
    constexpr quint64 LIST_POS = 28;
    constexpr quint64 NEXT_POS = 16;
    constexpr quint64 GEOMETRY_POS = 128;
    std::vector<NDiskVolumes::NPartition> parts;
    quint64 start = 0;
    while(start < MAX_START && disk.Peek(start * SECTOR_SIZE, 4) != "RDSK")
    {
        start++;
    }
    if(start == MAX_START)
    {
        return parts;
    }
    NByteParser header(disk.ReadBlock(start * SECTOR_SIZE, SECTOR_SIZE));
    header.Seek(LIST_POS);
    QSet<quint32> known;
    for(quint32 block = header.ReadBe32(); !known.contains(block) && known.size() < MAX_PARTITIONS;)
    {
        known.insert(block);
        const QByteArray bytes = disk.Peek(block * SECTOR_SIZE, SECTOR_SIZE);
        if(bytes.size() != static_cast<qsizetype>(SECTOR_SIZE) || !bytes.startsWith("PART"))
        {
            break;
        }
        NByteParser entry(bytes);
        entry.Seek(NEXT_POS);
        block = entry.ReadBe32();
        entry.Seek(GEOMETRY_POS + sizeof(quint32));
        const quint64 blockSize = quint64{ entry.ReadBe32() } * sizeof(quint32);
        entry.Skip(sizeof(quint32));
        const quint64 heads = entry.ReadBe32();
        entry.Skip(sizeof(quint32));
        const quint64 trackBlocks = entry.ReadBe32();
        entry.Skip(3 * sizeof(quint32));
        const quint64 first = entry.ReadBe32();
        const quint64 last = entry.ReadBe32();
        constexpr quint64 MAX_NUMBER = 1 << 20; // so that nothing overflows
        if(blockSize > MAX_NUMBER || heads > MAX_NUMBER || trackBlocks > MAX_NUMBER || last > MAX_NUMBER || first > last)
        {
            ThrowDamaged();
        }
        const quint64 blocks = heads * trackBlocks;
        if(blocks <= disk.GetSize())
        {
            Add(parts, first * blocks * blockSize, (last - first + 1) * blocks * blockSize, disk);
        }
    }
    return parts;
}

}
