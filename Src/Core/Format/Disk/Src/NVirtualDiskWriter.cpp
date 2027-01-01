#include "NVirtualDiskWriter.h"

#include <QUuid>

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NDiskLayout.h"
#include "NTimeEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 SECTOR_SIZE = 512;

// The number of the block in the container, for each block of the disk that has data
using NPlaces = std::vector<std::optional<quint32>>;
using NAddBlock = std::function<void(std::span<const quint8> block)>;

// Hands over the blocks that are not only zeros.
NPlaces CopyBlocks(const NPackLayout& disk, const NPackInput& input, size_t blockSize, const NAddBlock& add)
{
    NPlaces places;
    quint32 used = 0;
    disk.ReadBlocks(input, blockSize, [&](std::span<const quint8> block, quint64 count)
                    {
                        if(block.empty())
                        {
                            places.insert(places.end(), count, std::nullopt);
                            return;
                        }
                        places.push_back(used);
                        used++;
                        add(block);
                    });
    return places;
}

quint64 CountBlocks(quint64 size, quint64 blockSize)
{
    return (size + blockSize - 1) / blockSize;
}

void AddId(NByteBuilder& builder, const QUuid& id)
{
    builder.AddLe(id.data1);
    builder.AddLe(id.data2);
    builder.AddLe(id.data3);
    builder.AddBytes(std::span<const quint8>(id.data4, sizeof(id.data4)));
}

void Pad(NFileWriter& out, quint64 alignment)
{
    out.Write(std::vector<quint8>((0 - out.GetPos()) % alignment));
}

// Adds up all bytes. The field for the sum is zero at that time.
std::vector<quint8> WithVhdSum(const NByteBuilder& builder, size_t sumPos)
{
    std::vector<quint8> bytes = builder.GetBytes();
    const quint32 sum = ~std::accumulate(bytes.begin(), bytes.end(), quint32{ 0 });
    qToBigEndian(sum, bytes.data() + sumPos);
    return bytes;
}

// Old programs want to know a number of cylinders, heads, and sectors. The rules are in the description of the format.
quint32 GetVhdGeometry(quint64 sectors)
{
    constexpr quint64 MAX_CYLINDERS = 65535;
    constexpr quint64 MAX_SECTORS = MAX_CYLINDERS * 16 * 255;
    sectors = std::min(sectors, MAX_SECTORS);
    quint64 perTrack = 255;
    quint64 heads = 16;
    quint64 cylinderHeads = sectors / perTrack;
    if(sectors < MAX_CYLINDERS * 16 * 63)
    {
        perTrack = 17;
        cylinderHeads = sectors / perTrack;
        heads = std::max<quint64>((cylinderHeads + 1023) / 1024, 4);
        if(cylinderHeads >= heads * 1024 || heads > 16)
        {
            perTrack = 31;
            heads = 16;
            cylinderHeads = sectors / perTrack;
        }
        if(cylinderHeads >= heads * 1024)
        {
            perTrack = 63;
            heads = 16;
            cylinderHeads = sectors / perTrack;
        }
    }
    return static_cast<quint32>((cylinderHeads / heads) << 16 | heads << 8 | perTrack);
}

void WriteVhd(const NPackLayout& disk, const NPackInput& input, NFileWriter& out)
{
    constexpr size_t BLOCK_SIZE = 2 * 1024 * 1024;
    constexpr quint64 BITMAP_SIZE = BLOCK_SIZE / SECTOR_SIZE / 8; // which sectors are used
    constexpr quint64 FOOTER_SIZE = 512;
    constexpr quint64 HEADER_SIZE = 1024;
    constexpr quint64 TABLE_POS = FOOTER_SIZE + HEADER_SIZE;
    constexpr quint64 MAX_DISK_SIZE = 2040ULL * 1024 * 1024 * 1024;
    constexpr quint32 VERSION = 0x00010000;
    constexpr quint32 KIND_DYNAMIC = 3;
    constexpr quint32 UNUSED = 0xFFFFFFFF;
    constexpr qint64 YEAR_2000 = 946684800;
    if(disk.GetSize() > MAX_DISK_SIZE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    NByteBuilder footer;
    footer.AddBytes(QByteArrayLiteral("conectix"));
    footer.AddBe(quint32{ 2 }); // always set
    footer.AddBe(VERSION);
    footer.AddBe(FOOTER_SIZE); // where the header is
    footer.AddBe(static_cast<quint32>(NTimeEncoder::ToUnix(QDateTime::currentDateTimeUtc()) - YEAR_2000));
    footer.AddBytes(QByteArrayLiteral("nazp"));
    footer.AddBe(VERSION);
    footer.AddBytes(QByteArrayLiteral("Wi2k"));
    footer.AddBe(disk.GetSize());
    footer.AddBe(disk.GetSize());
    footer.AddBe(GetVhdGeometry(disk.GetSize() / SECTOR_SIZE));
    footer.AddBe(KIND_DYNAMIC);
    const size_t footerSumPos = footer.GetBytes().size();
    footer.AddBe(quint32{ 0 });
    footer.AddBytes(QUuid::createUuid().toRfc4122());
    footer.Pad(FOOTER_SIZE);
    const std::vector<quint8> footerBytes = WithVhdSum(footer, footerSumPos);

    const quint32 blockCount = static_cast<quint32>(CountBlocks(disk.GetSize(), BLOCK_SIZE));
    NByteBuilder header;
    header.AddBytes(QByteArrayLiteral("cxsparse"));
    header.AddBe(std::numeric_limits<quint64>::max());
    header.AddBe(TABLE_POS);
    header.AddBe(VERSION);
    header.AddBe(blockCount);
    header.AddBe(static_cast<quint32>(BLOCK_SIZE));
    const size_t headerSumPos = header.GetBytes().size();
    header.AddBe(quint32{ 0 });
    header.Pad(HEADER_SIZE);

    out.Write(footerBytes);
    out.Write(WithVhdSum(header, headerSumPos));
    out.Write(std::vector<quint8>(CountBlocks(blockCount * sizeof(quint32), SECTOR_SIZE) * SECTOR_SIZE, 0xFF));
    const quint64 dataStart = out.GetPos();
    const std::vector<quint8> bitmap(BITMAP_SIZE, 0xFF);
    const NPlaces places = CopyBlocks(disk, input, BLOCK_SIZE, [&](std::span<const quint8> block)
                                      {
                                          out.Write(bitmap);
                                          out.Write(block);
                                      });
    out.Write(footerBytes);
    NByteBuilder table;
    for(const std::optional<quint32> place : places)
    {
        table.AddBe(place ? static_cast<quint32>((dataStart + *place * (BITMAP_SIZE + BLOCK_SIZE)) / SECTOR_SIZE) : UNUSED);
    }
    out.WriteAt(TABLE_POS, table.GetBytes());
}

void WriteVdi(const NPackLayout& disk, const NPackInput& input, NFileWriter& out)
{
    constexpr size_t BLOCK_SIZE = 1024 * 1024;
    constexpr quint64 TABLE_POS = 512;
    constexpr quint32 MAGIC = 0xBEDA107F;
    constexpr quint32 VERSION = 0x00010001;
    constexpr quint32 HEADER_SIZE = 400;
    constexpr quint32 KIND_DYNAMIC = 1;
    constexpr quint32 UNUSED = 0xFFFFFFFF;
    constexpr size_t TEXT_SIZE = 64;
    constexpr size_t COMMENT_SIZE = 256;
    const quint64 blockCount = CountBlocks(disk.GetSize(), BLOCK_SIZE);
    const quint64 dataStart = CountBlocks(TABLE_POS + blockCount * sizeof(quint32), BLOCK_SIZE) * BLOCK_SIZE;
    out.Write(std::vector<quint8>(dataStart));
    const NPlaces places = CopyBlocks(disk, input, BLOCK_SIZE, [&out](std::span<const quint8> block)
                                      {
                                          out.Write(block);
                                      });
    NByteBuilder header;
    header.AddBytes(QByteArrayLiteral("<<< Oracle VM VirtualBox Disk Image >>>\n").leftJustified(TEXT_SIZE, '\0'));
    header.AddLe(MAGIC);
    header.AddLe(VERSION);
    header.AddLe(HEADER_SIZE);
    header.AddLe(KIND_DYNAMIC);
    header.AddLe(quint32{ 0 });
    header.AddBytes(std::vector<quint8>(COMMENT_SIZE));
    header.AddLe(static_cast<quint32>(TABLE_POS));
    header.AddLe(static_cast<quint32>(dataStart));
    header.AddLe(quint32{ 0 }); // cylinders, heads, and sectors are not used
    header.AddLe(quint32{ 0 });
    header.AddLe(quint32{ 0 });
    header.AddLe(static_cast<quint32>(SECTOR_SIZE));
    header.AddLe(quint32{ 0 });
    header.AddLe(disk.GetSize());
    header.AddLe(static_cast<quint32>(BLOCK_SIZE));
    header.AddLe(quint32{ 0 }); // more data in front of each block
    header.AddLe(static_cast<quint32>(blockCount));
    header.AddLe(static_cast<quint32>((out.GetPos() - dataStart) / BLOCK_SIZE));
    AddId(header, QUuid::createUuid());
    AddId(header, QUuid::createUuid());
    AddId(header, QUuid());
    AddId(header, QUuid());
    header.Pad(TABLE_POS);
    for(const std::optional<quint32> place : places)
    {
        header.AddLe(place.value_or(UNUSED));
    }
    out.WriteAt(0, header.GetBytes());
}

void WriteQcow(const NPackLayout& disk, const NPackInput& input, NFileWriter& out)
{
    constexpr quint32 CLUSTER_BITS = 16;
    constexpr size_t CLUSTER_SIZE = size_t{ 1 } << CLUSTER_BITS;
    constexpr quint64 PER_TABLE = CLUSTER_SIZE / sizeof(quint64);
    constexpr quint64 COUNTS_PER_CLUSTER = CLUSTER_SIZE / sizeof(quint16);
    constexpr quint64 IS_USED_ONCE = 1ULL << 63;
    constexpr quint32 VERSION = 2;
    // The header, a table of tables, those tables, the data, and then a count for each cluster in the file
    const quint64 clusterCount = CountBlocks(disk.GetSize(), CLUSTER_SIZE);
    const quint64 tableCount = CountBlocks(clusterCount, PER_TABLE);
    const quint64 topClusters = CountBlocks(tableCount, PER_TABLE);
    const quint64 dataStart = (1 + topClusters + tableCount) * CLUSTER_SIZE;
    out.Write(std::vector<quint8>(dataStart));
    const NPlaces places = CopyBlocks(disk, input, CLUSTER_SIZE, [&out](std::span<const quint8> block)
                                      {
                                          out.Write(block);
                                      });
    const quint64 countStart = out.GetPos();
    const quint64 usedClusters = countStart / CLUSTER_SIZE;
    quint64 countClusters = 0;
    quint64 listClusters = 0;
    bool isStable = false;
    while(!isStable)
    {
        const quint64 needed = CountBlocks(usedClusters + countClusters + listClusters, COUNTS_PER_CLUSTER);
        const quint64 neededLists = CountBlocks(needed, PER_TABLE);
        isStable = needed == countClusters && neededLists == listClusters;
        countClusters = needed;
        listClusters = neededLists;
    }
    NByteBuilder counts;
    for(quint64 cluster = 0; cluster < usedClusters + countClusters + listClusters; cluster++)
    {
        counts.AddBe(quint16{ 1 });
    }
    out.Write(counts.GetBytes());
    Pad(out, CLUSTER_SIZE);
    const quint64 listStart = out.GetPos();
    NByteBuilder list;
    for(quint64 index = 0; index < countClusters; index++)
    {
        list.AddBe(countStart + index * CLUSTER_SIZE);
    }
    out.Write(list.GetBytes());
    Pad(out, CLUSTER_SIZE);

    NByteBuilder start;
    start.AddBytes(QByteArray("QFI\xFB", 4));
    start.AddBe(VERSION);
    start.AddBe(quint64{ 0 }); // no other file below this
    start.AddBe(quint32{ 0 });
    start.AddBe(CLUSTER_BITS);
    start.AddBe(disk.GetSize());
    start.AddBe(quint32{ 0 });
    start.AddBe(static_cast<quint32>(tableCount));
    start.AddBe(quint64{ CLUSTER_SIZE });
    start.AddBe(listStart);
    start.AddBe(static_cast<quint32>(listClusters));
    start.AddBe(quint32{ 0 }); // snapshots
    start.AddBe(quint64{ 0 });
    start.Pad(CLUSTER_SIZE);
    for(quint64 index = 0; index < tableCount; index++)
    {
        start.AddBe(((1 + topClusters + index) * CLUSTER_SIZE) | IS_USED_ONCE);
    }
    start.Pad(CLUSTER_SIZE);
    for(const std::optional<quint32> place : places)
    {
        start.AddBe(place ? (dataStart + *place * CLUSTER_SIZE) | IS_USED_ONCE : 0);
    }
    out.WriteAt(0, start.GetBytes());
}

void WriteVmdk(const NPackLayout& disk, const NPackInput& input, NFileWriter& out)
{
    constexpr size_t BLOCK_SIZE = 64 * 1024;
    constexpr quint64 BLOCK_SECTORS = BLOCK_SIZE / SECTOR_SIZE;
    constexpr quint64 PER_TABLE = 512;
    constexpr quint64 TABLE_SECTORS = PER_TABLE * sizeof(quint32) / SECTOR_SIZE;
    constexpr quint64 TEXT_SECTORS = 20;
    constexpr quint64 TEXT_POS = 1;
    constexpr quint32 VERSION = 1;
    constexpr quint32 FLAGS = 3; // checks for line ends, and two copies of the tables
    constexpr quint64 HEAD_COUNT = 16;
    constexpr quint64 TRACK_SECTORS = 63;
    const quint64 sectorCount = CountBlocks(disk.GetSize(), BLOCK_SIZE) * BLOCK_SECTORS;
    const quint64 tableCount = CountBlocks(sectorCount / BLOCK_SECTORS, PER_TABLE);
    const quint64 topSectors = CountBlocks(tableCount * sizeof(quint32), SECTOR_SIZE);
    const quint64 copySectors = topSectors + tableCount * TABLE_SECTORS;
    const std::array<quint64, 2> copies{ TEXT_POS + TEXT_SECTORS, TEXT_POS + TEXT_SECTORS + copySectors };
    const quint64 dataStart = CountBlocks(copies.back() + copySectors, BLOCK_SECTORS) * BLOCK_SECTORS;
    if(dataStart + sectorCount > std::numeric_limits<quint32>::max())
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    out.Write(std::vector<quint8>(dataStart * SECTOR_SIZE));
    const NPlaces places = CopyBlocks(disk, input, BLOCK_SIZE, [&out](std::span<const quint8> block)
                                      {
                                          out.Write(block);
                                      });
    NByteBuilder start;
    start.AddBytes(QByteArrayLiteral("KDMV"));
    start.AddLe(VERSION);
    start.AddLe(FLAGS);
    start.AddLe(sectorCount);
    start.AddLe(BLOCK_SECTORS);
    start.AddLe(TEXT_POS);
    start.AddLe(TEXT_SECTORS);
    start.AddLe(static_cast<quint32>(PER_TABLE));
    start.AddLe(copies[0]);
    start.AddLe(copies[1]);
    start.AddLe(dataStart);
    start.AddU8(0);
    start.AddBytes(QByteArrayLiteral("\n \r\n"));
    start.Pad(SECTOR_SIZE);
    const QString name = out.GetPath().section(QLatin1Char('/'), -1);
    const QString text = QStringLiteral("# Disk DescriptorFile\nversion=1\nCID=%1\nparentCID=ffffffff\ncreateType=\"monolithicSparse\"\n\n"
                                        "# Extent description\nRW %2 SPARSE \"%3\"\n\n"
                                        "# The Disk Data Base\n#DDB\n\nddb.virtualHWVersion = \"4\"\nddb.geometry.cylinders = \"%4\"\nddb.geometry.heads = \"%5\"\nddb.geometry.sectors = \"%6\"\nddb.adapterType = \"ide\"\n")
                             .arg(QUuid::createUuid().toString(QUuid::Id128).left(8))
                             .arg(sectorCount)
                             .arg(name)
                             .arg(std::min<quint64>(sectorCount / HEAD_COUNT / TRACK_SECTORS, 16383))
                             .arg(HEAD_COUNT)
                             .arg(TRACK_SECTORS);
    start.AddBytes(text.toUtf8().left(static_cast<qsizetype>(TEXT_SECTORS * SECTOR_SIZE)));
    start.AddBytes(std::vector<quint8>((TEXT_POS + TEXT_SECTORS) * SECTOR_SIZE - start.GetBytes().size()));
    for(const quint64 copy : copies)
    {
        for(quint64 index = 0; index < tableCount; index++)
        {
            start.AddLe(static_cast<quint32>(copy + topSectors + index * TABLE_SECTORS));
        }
        start.Pad(SECTOR_SIZE);
        for(quint64 index = 0; index < tableCount * PER_TABLE; index++)
        {
            const std::optional<quint32> place = index < places.size() ? places[index] : std::nullopt;
            start.AddLe(place ? static_cast<quint32>(dataStart + *place * BLOCK_SECTORS) : quint32{ 0 });
        }
    }
    out.WriteAt(0, start.GetBytes());
}

}

QStringList NVirtualDiskWriter::GetSuffixes() const
{
    return { QStringLiteral("vhd"), QStringLiteral("vdi"), QStringLiteral("qcow2"), QStringLiteral("vmdk") };
}

QList<NPackSlot> NVirtualDiskWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    const QList<NPackSlot> places = NDiskLayout::GetSlots();
    return places;
}

bool NVirtualDiskWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NVirtualDiskWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const NPackLayout disk = NDiskLayout::Make(job, NDiskTable::MBR, false);
    if(job.suffix == QLatin1StringView("vhd"))
    {
        WriteVhd(disk, input, out);
    }
    else if(job.suffix == QLatin1StringView("vdi"))
    {
        WriteVdi(disk, input, out);
    }
    else if(job.suffix == QLatin1StringView("qcow2"))
    {
        WriteQcow(disk, input, out);
    }
    else
    {
        WriteVmdk(disk, input, out);
    }
}

}
