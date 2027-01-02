#include "NQcowImage.h"

#include "NByteParser.h"
#include "NInflateDecoder.h"
#include "NMemorySource.h"
#include "NVirtualDisk.h"
#include "NZstdDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 SECTOR_SIZE = NVirtualDisk::SECTOR_SIZE;
constexpr quint64 MAX_TABLE_SIZE = 64 * 1024 * 1024;

// What both versions have in common
struct NQcowHead
{
    quint64 size = 0;
    quint64 listStart = 0; // the places of the tables
    unsigned clusterBits = 0;
    unsigned tableBits = 0; // the number of clusters in one table
    bool isFirst = false;   // version 1
    bool hasParts = false;  // Each cluster has 32 parts.
};

template <typename TDecoder>
[[nodiscard]] std::vector<quint8> Unpack(const QByteArray& packed, size_t size)
{
    std::vector<quint8> plain(size);
    TDecoder decoder(MakeInput(std::make_unique<NMemorySource>(packed)));
    plain.resize(decoder.ReadFully(plain.data(), plain.size()));
    return plain;
}

// In both versions, the lower bits are the place of packed data, and the bits above are its size.
[[nodiscard]] NExtent GetPacked(const NFileReader& file, const NQcowHead& head, quint64 entry)
{
    constexpr unsigned FIRST_BITS = 63;
    constexpr unsigned SECOND_BITS = 70;
    const unsigned placeBits = (head.isFirst ? FIRST_BITS : SECOND_BITS) - head.clusterBits;
    const quint64 offset = entry & ((1ULL << placeBits) - 1);
    const quint64 fields = entry >> placeBits;
    NExtent packed{ offset, 0 };
    if(head.isFirst)
    {
        packed.size = fields & ((1ULL << head.clusterBits) - 1);
    }
    else
    {
        const quint64 sectors = (fields & ((1ULL << (head.clusterBits - 8)) - 1)) + 1;
        packed.size = sectors * SECTOR_SIZE - offset % SECTOR_SIZE;
    }
    packed.size = std::min(packed.size, file.GetSize() - std::min(offset, file.GetSize())); // The last sector can be cut off.
    return packed;
}

void AddParts(NDiskMap& map, quint64 offset, quint64 clusterSize, quint64 parts)
{
    constexpr unsigned PART_COUNT = 32;
    const quint64 partSize = clusterSize / PART_COUNT;
    for(unsigned part = 0; part < PART_COUNT && map.Remaining() > 0; part++)
    {
        const quint64 count = std::min(partSize, map.Remaining());
        if((parts >> (PART_COUNT + part) & 1) != 0)
        {
            map.AddFill(count);
        }
        else if((parts >> part & 1) != 0)
        {
            map.AddData(offset + part * partSize, count);
        }
        else
        {
            map.AddBase(count);
        }
    }
}

void AddCluster(const NFileReader& file, NDiskMap& map, const NQcowHead& head, NByteParser& table)
{
    constexpr quint64 OFFSET_MASK = 0x00FFFFFFFFFFFE00ULL;
    constexpr quint64 IS_ZERO = 1;
    const quint64 isPacked = 1ULL << (head.isFirst ? 63 : 62);
    const quint64 clusterSize = 1ULL << head.clusterBits;
    const quint64 count = std::min(clusterSize, map.Remaining());
    const quint64 entry = table.ReadBe64();
    const quint64 parts = head.hasParts ? table.ReadBe64() : 0;
    const quint64 offset = head.isFirst ? entry : entry & OFFSET_MASK;
    if((entry & isPacked) != 0)
    {
        map.AddPacked(GetPacked(file, head, entry & ~(isPacked | 1ULL << 63)), clusterSize, count);
    }
    else if(head.hasParts)
    {
        AddParts(map, offset, clusterSize, parts);
    }
    else if(!head.isFirst && (entry & IS_ZERO) != 0)
    {
        map.AddFill(count);
    }
    else if(offset == 0)
    {
        map.AddBase(count);
    }
    else
    {
        map.AddData(offset, count);
    }
}

}

bool NQcowImage::IsMatch(const QByteArray& head)
{
    const bool isMatch = head.startsWith(QByteArrayView("QFI\xFB", 4));
    return isMatch;
}

NDiskMap NQcowImage::Read(const NFileReaderPtr& file, unsigned depth)
{
    constexpr quint64 HEAD_SIZE = 48;
    constexpr quint64 FEATURES_OFFSET = 72;
    constexpr quint64 METHOD_OFFSET = 104;
    constexpr quint64 HAS_METHOD = 1 << 3;
    constexpr quint64 HAS_PARTS = 1 << 4;
    constexpr quint64 KNOWN_FEATURES = HAS_METHOD | HAS_PARTS | 1; // The last one tells that the image was not closed.
    constexpr quint64 MAX_NAME_SIZE = 4096;
    constexpr quint64 TABLE_MASK = 0x00FFFFFFFFFFFE00ULL;
    constexpr unsigned MIN_BITS = 9;
    constexpr unsigned MAX_BITS = 21;
    constexpr quint32 NEWEST = 3;
    NByteParser fields(file->ReadBlock(0, HEAD_SIZE));
    fields.Skip(4);
    const quint32 version = fields.ReadBe32();
    const quint64 nameStart = fields.ReadBe64();
    const quint32 nameSize = fields.ReadBe32();
    NQcowHead head;
    head.isFirst = version == 1;
    quint32 cipher = 0;
    quint64 features = 0;
    if(version == 0 || version > NEWEST)
    {
        ThrowUnsupported(QStringLiteral("QCOW %1").arg(version));
    }
    if(head.isFirst)
    {
        fields.Skip(sizeof(quint32)); // the time
        head.size = fields.ReadBe64();
        head.clusterBits = fields.ReadU8();
        head.tableBits = fields.ReadU8();
        fields.Skip(sizeof(quint16));
        cipher = fields.ReadBe32();
        head.listStart = fields.ReadBe64();
    }
    else
    {
        head.clusterBits = fields.ReadBe32();
        head.size = fields.ReadBe64();
        cipher = fields.ReadBe32();
        fields.Skip(sizeof(quint32)); // the number of tables
        head.listStart = fields.ReadBe64();
        features = version == NEWEST ? NByteParser(file->ReadBlock(FEATURES_OFFSET, sizeof(quint64))).ReadBe64() : 0;
        head.hasParts = (features & HAS_PARTS) != 0;
        head.tableBits = head.clusterBits - (head.hasParts ? 4 : 3);
    }
    if(head.size == 0 || head.clusterBits < MIN_BITS || head.clusterBits > MAX_BITS || head.tableBits > MAX_BITS)
    {
        ThrowDamaged();
    }
    if(cipher != 0 || (features & ~KNOWN_FEATURES) != 0)
    {
        ThrowUnsupported(cipher != 0 ? QStringLiteral("QCOW2, LUKS/AES") : QStringLiteral("QCOW2 %1").arg(features, 0, 16));
    }
    NDiskMap map(file, head.size);
    const bool isZstd = (features & HAS_METHOD) != 0 && NByteParser(file->ReadBlock(METHOD_OFFSET, 1)).ReadU8() == 1;
    map.SetUnpack(isZstd ? Unpack<NZstdDecoder> : Unpack<NInflateDecoder>);
    if(nameStart != 0 && nameSize > 0)
    {
        const QString name = QString::fromUtf8(file->ReadBlock(nameStart, std::min<quint64>(nameSize, MAX_NAME_SIZE)));
        map.SetBase(NVirtualDisk::OpenBase(*file, name, depth));
    }

    const quint64 clusterSize = 1ULL << head.clusterBits;
    const quint64 perTable = 1ULL << head.tableBits;
    const quint64 entrySize = head.hasParts ? 2 * sizeof(quint64) : sizeof(quint64);
    const quint64 tableCount = (head.size - 1) / clusterSize / perTable + 1;
    if(tableCount > MAX_TABLE_SIZE / sizeof(quint64))
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    NByteParser list(file->ReadBlock(head.listStart, tableCount * sizeof(quint64)));
    for(quint64 index = 0; index < tableCount; index++)
    {
        const quint64 entry = list.ReadBe64();
        const quint64 start = head.isFirst ? entry : entry & TABLE_MASK;
        if(start == 0)
        {
            map.AddBase(std::min(map.Remaining(), clusterSize * perTable));
            continue;
        }
        const quint64 count = std::min(perTable, (map.Remaining() - 1) / clusterSize + 1);
        NByteParser table(file->ReadBlock(start, count * entrySize));
        for(quint64 cluster = 0; cluster < count; cluster++)
        {
            AddCluster(*file, map, head, table);
        }
    }
    return map;
}

}
