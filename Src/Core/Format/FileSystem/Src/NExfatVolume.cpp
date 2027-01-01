#include "NExfatVolume.h"

#include <QTimeZone>
#include <QtEndian>

#include "NArchiveError.h"
#include "NByteParser.h"
#include "NNameDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 FIRST_CLUSTER = 2;
constexpr quint64 MAX_DIRECTORY_SIZE = 256ULL * 1024 * 1024;
constexpr quint64 ITEM_SIZE = 32;

// The time is a local time, and the offset to UTC comes in steps of 15 minutes.
[[nodiscard]] QDateTime ReadTime(quint32 value, quint8 hundredths, quint8 zone)
{
    constexpr int FIRST_YEAR = 1980;
    constexpr int STEP_SECONDS = 15 * 60;
    constexpr quint8 HAS_ZONE = 0x80;
    constexpr int ZONE_STEPS = 128;
    const QDate date(FIRST_YEAR + static_cast<int>(value >> 25), static_cast<int>((value >> 21) & 15), static_cast<int>((value >> 16) & 31));
    const QTime time(static_cast<int>((value >> 11) & 31), static_cast<int>((value >> 5) & 63), static_cast<int>((value & 31) * 2));
    QDateTime result;
    if((zone & HAS_ZONE) != 0)
    {
        const int steps = zone & (ZONE_STEPS - 1);
        const int seconds = (steps >= ZONE_STEPS / 2 ? steps - ZONE_STEPS : steps) * STEP_SECONDS;
        result = QDateTime(date, time, QTimeZone::utc()).addSecs(-seconds);
    }
    else
    {
        result = QDateTime(date, time);
    }
    constexpr int STEP_MILLISECONDS = 10;
    return result.isValid() ? result.addMSecs(hundredths * STEP_MILLISECONDS) : result;
}

}

NExfatVolume::NExfatVolume(NFileReaderPtr newFile)
    : file(std::move(newFile))
{
    constexpr quint64 HEADER_SIZE = 512;
    constexpr quint8 MIN_SECTOR_SHIFT = 9;
    constexpr quint8 MAX_SECTOR_SHIFT = 12;
    constexpr quint8 MAX_CLUSTER_SHIFT = 25;
    constexpr quint16 IS_SECOND_TABLE = 1;
    NByteParser header(this->file->ReadBlock(0, HEADER_SIZE));
    header.Seek(80);
    const quint32 tableSector = header.ReadLe32();
    const quint32 tableSectors = header.ReadLe32();
    const quint32 dataSector = header.ReadLe32();
    this->clusterCount = header.ReadLe32();
    const quint32 rootCluster = header.ReadLe32();
    header.Seek(106);
    const quint16 flags = header.ReadLe16();
    const quint8 sectorShift = header.ReadU8();
    const quint8 clusterShift = header.ReadU8();
    const quint8 tableCount = header.ReadU8();
    if(sectorShift < MIN_SECTOR_SHIFT || sectorShift > MAX_SECTOR_SHIFT || sectorShift + clusterShift > MAX_CLUSTER_SHIFT)
    {
        ThrowDamaged();
    }
    const quint64 tableSize = quint64{ tableSectors } << sectorShift;
    this->tableOffset = quint64{ tableSector } << sectorShift;
    this->tableOffset += tableCount > 1 && (flags & IS_SECOND_TABLE) != 0 ? tableSize : 0;
    this->dataOffset = quint64{ dataSector } << sectorShift;
    this->clusterSize = quint64{ 1 } << (sectorShift + clusterShift);
    if((quint64{ this->clusterCount } + FIRST_CLUSTER) * sizeof(quint32) > tableSize || this->tableOffset > this->file->GetSize())
    {
        ThrowDamaged();
    }

    NFile root;
    root.cluster = rootCluster;
    root.isDirectory = true;
    root.size = std::numeric_limits<quint64>::max(); // ends with its clusters
    root.validSize = root.size;
    this->files.push_back(root);
}

bool NExfatVolume::IsMatch(const NFileReader& file)
{
    const bool isMatch = file.Peek(3, 8) == QByteArrayLiteral("EXFAT   ");
    return isMatch;
}

quint64 NExfatVolume::GetRoot() const
{
    return 0;
}

std::optional<NVolume::NNode> NExfatVolume::ReadNode(quint64 id)
{
    const NFile& item = this->files.at(id);
    NNode node;
    node.entry.isDirectory = item.isDirectory;
    node.entry.modified = item.modified;
    node.entry.size = item.isDirectory ? 0 : static_cast<qint64>(item.size);
    node.hasData = !item.isDirectory;
    return node;
}

std::vector<NVolume::NName> NExfatVolume::ReadNames(quint64 id)
{
    constexpr quint8 FILE_ITEM = 0x85;
    constexpr quint8 STREAM_ITEM = 0xC0;
    constexpr quint8 NAME_ITEM = 0xC1;
    constexpr quint16 IS_DIRECTORY = 0x10;
    constexpr quint8 IS_IN_ORDER = 2;
    constexpr quint64 NAME_BYTES = 30;
    NByteParser parser(NRunSource::ReadAll(this->file, ReadRuns(this->files.at(id), MAX_DIRECTORY_SIZE), MAX_DIRECTORY_SIZE));
    std::vector<NName> names;
    while(parser.GetLeft() >= ITEM_SIZE)
    {
        const quint64 start = parser.GetPos();
        const quint8 type = parser.ReadU8();
        if(type == 0)
        {
            break;
        }
        const quint8 extraItems = parser.ReadU8();
        if(type != FILE_ITEM || extraItems < 2 || parser.GetLeft() < extraItems * ITEM_SIZE)
        {
            parser.Seek(start + ITEM_SIZE);
            continue;
        }
        NFile item;
        parser.Skip(sizeof(quint16)); // checksum
        item.isDirectory = (parser.ReadLe16() & IS_DIRECTORY) != 0;
        parser.Seek(start + 12);
        const quint32 time = parser.ReadLe32();
        parser.Seek(start + 21);
        const quint8 hundredths = parser.ReadU8();
        parser.Skip(1);
        item.modified = ReadTime(time, hundredths, parser.ReadU8());

        parser.Seek(start + ITEM_SIZE);
        if(parser.ReadU8() != STREAM_ITEM)
        {
            parser.Seek(start + ITEM_SIZE);
            continue;
        }
        item.isInOrder = (parser.ReadU8() & IS_IN_ORDER) != 0;
        parser.Skip(1);
        const quint8 nameLength = parser.ReadU8();
        parser.Skip(sizeof(quint32));
        item.validSize = parser.ReadLe64();
        parser.Skip(sizeof(quint32));
        item.cluster = parser.ReadLe32();
        item.size = parser.ReadLe64();
        if(item.size > this->clusterCount * this->clusterSize || item.validSize > item.size)
        {
            ThrowDamaged();
        }
        QByteArray name;
        for(int index = 2; index <= extraItems; index++)
        {
            if(parser.ReadU8() != NAME_ITEM)
            {
                parser.Skip(ITEM_SIZE - 1);
                continue;
            }
            parser.Skip(1);
            name += parser.ReadBytes(NAME_BYTES);
        }
        names.push_back({ this->files.size(), NNameDecoder::DecodeUtf16(name.left(nameLength * 2)) });
        this->files.push_back(std::move(item));
    }
    return names;
}

NSourcePtr NExfatVolume::OpenData(quint64 id) const
{
    const NFile& item = this->files.at(id);
    std::vector<NDataRun> runs = ReadRuns(item, item.size);
    NRunSource::Cut(runs, item.validSize);
    runs.push_back({ std::nullopt, item.size - item.validSize });
    NSourcePtr source = std::make_unique<NRunSource>(this->file, std::move(runs));
    return source;
}

std::vector<NDataRun> NExfatVolume::ReadRuns(const NFile& item, quint64 maxSize) const
{
    std::vector<NDataRun> runs;
    if(item.size == 0)
    {
        return runs;
    }
    if(item.isInOrder)
    {
        const quint64 count = (item.size + this->clusterSize - 1) / this->clusterSize;
        runs.push_back({ GetOffset(item.cluster, count), count * this->clusterSize });
        return runs;
    }
    constexpr size_t CACHED_ITEMS = 16384; // of the table
    QByteArray cache;
    quint64 cacheStart = 0;
    quint32 cluster = item.cluster;
    quint64 size = 0;
    while(cluster >= FIRST_CLUSTER && cluster - FIRST_CLUSTER < this->clusterCount && size < item.size)
    {
        if(size >= maxSize && item.size != maxSize)
        {
            ThrowDamaged(); // a directory that is too long or a loop
        }
        const quint64 offset = GetOffset(cluster, 1);
        if(!runs.empty() && *runs.back().offset + runs.back().size == offset)
        {
            runs.back().size += this->clusterSize;
        }
        else
        {
            runs.push_back({ offset, this->clusterSize });
        }
        size += this->clusterSize;
        const quint64 chunk = cluster / CACHED_ITEMS * CACHED_ITEMS;
        if(cache.isEmpty() || chunk != cacheStart)
        {
            cache = this->file->Peek(this->tableOffset + chunk * sizeof(quint32), CACHED_ITEMS * sizeof(quint32));
            cacheStart = chunk;
        }
        const qsizetype position = static_cast<qsizetype>((cluster - chunk) * sizeof(quint32));
        if(position + static_cast<qsizetype>(sizeof(quint32)) > cache.size())
        {
            ThrowDamaged();
        }
        cluster = qFromLittleEndian<quint32>(cache.constData() + position);
    }
    return runs;
}

quint64 NExfatVolume::GetOffset(quint32 cluster, quint64 count) const
{
    if(cluster < FIRST_CLUSTER || cluster - FIRST_CLUSTER >= this->clusterCount || count > this->clusterCount - (cluster - FIRST_CLUSTER))
    {
        ThrowDamaged();
    }
    return this->dataOffset + (cluster - FIRST_CLUSTER) * this->clusterSize;
}

}
