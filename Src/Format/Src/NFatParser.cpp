#include "NFatParser.h"

#include <QtEndian>

#include "NByteParser.h"
#include "NFileSource.h"
#include "NNameDecoder.h"
#include "NTimeDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 BOOT_SIZE = 512;
constexpr quint32 FIRST_CLUSTER = 2;
constexpr quint32 CLUSTER_MASK = 0x0FFFFFFF;
constexpr qsizetype ITEM_SIZE = 32;
constexpr int MAX_DEPTH = 128;
constexpr quint64 MAX_DIRECTORY_SIZE = 64 * 1024 * 1024;

constexpr quint8 ATTRIBUTE_VOLUME = 0x08;
constexpr quint8 ATTRIBUTE_DIRECTORY = 0x10;
constexpr quint8 ATTRIBUTE_LONG_NAME = 0x0F;

// Collects the parts of a long name, which are stored in front of the file, the last one first.
class NLongName final
{
public:
    void Add(const QByteArray& item)
    {
        constexpr quint8 LAST_PART = 0x40;
        constexpr quint8 NUMBER_MASK = 0x1F;
        constexpr qsizetype CHECKSUM_POS = 13;
        const quint8 order = static_cast<quint8>(item.at(0));
        const quint8 newChecksum = static_cast<quint8>(item.at(CHECKSUM_POS));
        if((order & LAST_PART) != 0)
        {
            this->text.clear();
            this->nextNumber = order & NUMBER_MASK;
            this->checksum = newChecksum;
        }
        if(this->nextNumber == 0 || (order & NUMBER_MASK) != this->nextNumber || newChecksum != this->checksum)
        {
            Clear();
            return;
        }
        this->nextNumber--;
        this->text.prepend(NNameDecoder::DecodeUtf16(item.sliced(1, 10) + item.sliced(14, 12) + item.sliced(28, 4)));
    }

    void Clear()
    {
        this->text.clear();
        this->nextNumber = 0;
    }

    // Returns an empty text if the long name does not belong to the file.
    [[nodiscard]] QString Take(const QByteArray& shortName)
    {
        quint8 sum = 0;
        for(const char character : shortName)
        {
            sum = static_cast<quint8>(std::rotr(sum, 1) + static_cast<quint8>(character));
        }
        const bool isComplete = !this->text.isEmpty() && this->nextNumber == 0 && sum == this->checksum;
        QString name = isComplete ? this->text : QString();
        const qsizetype end = name.indexOf(QChar(0));
        name.truncate(end < 0 ? name.size() : end);
        Clear();
        return name;
    }

private:
    QString text;
    int nextNumber = 0;
    quint8 checksum = 0;
};

}

NFatParser::NFatParser(NFileReaderPtr file, quint64 start)
    : file(std::move(file))
    , start(start)
{
    const std::optional<NLayout> found = ReadLayout(*this->file, start);
    if(!found)
    {
        ThrowDamaged();
    }
    this->layout = *found;
    this->table = this->file->ReadBlock(start + this->layout.tableOffset, this->layout.tableSize);
}

std::optional<NFatParser::NLayout> NFatParser::ReadLayout(const NFileReader& file, quint64 start)
{
    constexpr quint16 MIN_SECTOR_SIZE = 512;
    constexpr quint16 MAX_SECTOR_SIZE = 4096;
    constexpr quint8 MAX_TABLES = 4;
    constexpr quint64 MAX_FAT12_CLUSTERS = 4084;
    constexpr quint64 MAX_FAT16_CLUSTERS = 65524;
    constexpr quint8 MIN_MEDIA = 0xF0;
    const QByteArray boot = file.Peek(start, BOOT_SIZE);
    if(boot.size() < static_cast<qsizetype>(BOOT_SIZE))
    {
        return std::nullopt;
    }
    NByteParser parser(boot);
    constexpr quint64 FIELDS_OFFSET = 11;
    parser.Seek(FIELDS_OFFSET);
    const quint16 sectorSize = parser.ReadLe16();
    const quint8 clusterSectors = parser.ReadU8();
    const quint16 reservedSectors = parser.ReadLe16();
    const quint8 tableCount = parser.ReadU8();
    const quint16 rootItems = parser.ReadLe16();
    quint64 sectorCount = parser.ReadLe16();
    NLayout layout;
    layout.media = parser.ReadU8();
    quint64 tableSectors = parser.ReadLe16();
    constexpr quint64 LARGE_COUNT_OFFSET = 32;
    parser.Seek(LARGE_COUNT_OFFSET);
    // Atari disks have a program here, so use the large count only if the small one is missing.
    const quint32 largeCount = parser.ReadLe32();
    sectorCount = sectorCount == 0 ? largeCount : sectorCount;
    const bool isLarge = tableSectors == 0;
    if(isLarge)
    {
        tableSectors = parser.ReadLe32();
        parser.Skip(sizeof(quint32)); // flags and version
        layout.rootCluster = parser.ReadLe32();
    }

    const bool isPlausible = std::has_single_bit(sectorSize) && sectorSize >= MIN_SECTOR_SIZE && sectorSize <= MAX_SECTOR_SIZE && std::has_single_bit(clusterSectors) && reservedSectors > 0 && tableCount > 0 && tableCount <= MAX_TABLES && tableSectors > 0 && sectorCount > 0 && layout.media >= MIN_MEDIA && (rootItems == 0) == isLarge && rootItems * ITEM_SIZE % sectorSize == 0;
    if(!isPlausible)
    {
        return std::nullopt;
    }
    layout.clusterSize = quint64{ sectorSize } * clusterSectors;
    layout.tableOffset = quint64{ reservedSectors } * sectorSize;
    layout.tableSize = tableSectors * sectorSize;
    layout.rootOffset = layout.tableOffset + tableCount * layout.tableSize;
    layout.rootSize = quint64{ rootItems } * ITEM_SIZE;
    layout.dataOffset = layout.rootOffset + layout.rootSize;
    layout.totalSize = sectorCount * sectorSize;
    if(layout.dataOffset >= layout.totalSize)
    {
        return std::nullopt;
    }
    layout.clusterCount = (layout.totalSize - layout.dataOffset) / layout.clusterSize;
    if(isLarge)
    {
        layout.kind = NKind::FAT32;
    }
    else if(layout.clusterCount > MAX_FAT12_CLUSTERS)
    {
        layout.kind = NKind::FAT16;
    }
    if(layout.kind == NKind::FAT16 && layout.clusterCount > MAX_FAT16_CLUSTERS)
    {
        return std::nullopt;
    }
    return layout;
}

bool NFatParser::IsMatch(const NFileReader& file, quint64 start)
{
    const std::optional<NLayout> layout = ReadLayout(file, start);
    if(!layout || start + layout->totalSize > file.GetSize())
    {
        return false;
    }
    // The table starts with the kind of the disk.
    const QByteArray tableStart = file.Peek(start + layout->tableOffset, 2);
    const bool isMatch = tableStart.size() == 2 && static_cast<quint8>(tableStart.at(0)) == layout->media && static_cast<quint8>(tableStart.at(1)) == 0xFF;
    return isMatch;
}

std::vector<quint64> NFatParser::FindAll(const NFileReader& file)
{
    constexpr quint64 PARTITIONS_OFFSET = 446;
    constexpr int PARTITION_COUNT = 4;
    constexpr quint8 KIND_GPT = 0xEE;
    constexpr quint64 SECTOR_SIZE = 512;
    std::vector<quint64> starts;
    if(IsMatch(file, 0))
    {
        starts.push_back(0);
        return starts;
    }
    const QByteArray boot = file.Peek(0, BOOT_SIZE);
    if(!boot.endsWith("\x55\xAA"))
    {
        return starts;
    }

    std::vector<quint64> candidates;
    NByteParser partitions(boot);
    partitions.Seek(PARTITIONS_OFFSET);
    bool hasGpt = false;
    for(int index = 0; index < PARTITION_COUNT; index++)
    {
        partitions.Skip(sizeof(quint32));
        const quint8 kind = partitions.ReadU8();
        partitions.Skip(3);
        candidates.push_back(partitions.ReadLe32() * SECTOR_SIZE);
        partitions.Skip(sizeof(quint32));
        hasGpt = hasGpt || kind == KIND_GPT;
    }
    if(hasGpt)
    {
        constexpr quint64 HEADER_SIZE = 92;
        constexpr quint64 TABLE_FIELD = 72;
        constexpr quint32 MAX_COUNT = 256;
        constexpr quint32 MIN_ITEM_SIZE = 128;
        constexpr quint64 START_FIELD = 32;
        const QByteArray header = file.Peek(SECTOR_SIZE, HEADER_SIZE);
        if(header.size() < static_cast<qsizetype>(HEADER_SIZE) || !header.startsWith("EFI PART"))
        {
            return starts;
        }
        candidates.clear();
        NByteParser parser(header);
        parser.Seek(TABLE_FIELD);
        const quint64 tableOffset = parser.ReadLe64() * SECTOR_SIZE;
        const quint32 count = std::min(parser.ReadLe32(), MAX_COUNT);
        const quint32 itemSize = parser.ReadLe32();
        for(quint32 index = 0; index < count && itemSize >= MIN_ITEM_SIZE; index++)
        {
            const QByteArray item = file.Peek(tableOffset + quint64{ index } * itemSize + START_FIELD, sizeof(quint64));
            if(item.size() < static_cast<qsizetype>(sizeof(quint64)))
            {
                break;
            }
            candidates.push_back(qFromLittleEndian<quint64>(item.constData()) * SECTOR_SIZE);
        }
    }
    for(const quint64 candidate : candidates)
    {
        if(candidate > 0 && candidate < file.GetSize() && IsMatch(file, candidate))
        {
            starts.push_back(candidate);
        }
    }
    return starts;
}

std::optional<quint32> NFatParser::GetNextCluster(quint32 cluster) const
{
    quint64 offset = 0;
    size_t size = 0;
    quint32 end = 0; // this and higher numbers mark the end of a chain
    switch(this->layout.kind)
    {
    case NKind::FAT12:
        offset = cluster + quint64{ cluster } / 2;
        size = sizeof(quint16);
        end = 0xFF8;
        break;
    case NKind::FAT16:
        offset = quint64{ cluster } * 2;
        size = sizeof(quint16);
        end = 0xFFF8;
        break;
    case NKind::FAT32:
        offset = quint64{ cluster } * 4;
        size = sizeof(quint32);
        end = 0x0FFFFFF8;
        break;
    }
    if(cluster < FIRST_CLUSTER || offset + size > static_cast<quint64>(this->table.size()))
    {
        ThrowDamaged();
    }
    const char* const item = this->table.constData() + offset;
    quint32 next = 0;
    switch(this->layout.kind)
    {
    case NKind::FAT12:
        // Two numbers of 12 bits share three bytes.
        next = cluster % 2 == 0 ? qFromLittleEndian<quint16>(item) & 0x0FFFU : qFromLittleEndian<quint16>(item) >> 4;
        break;
    case NKind::FAT16:
        next = qFromLittleEndian<quint16>(item);
        break;
    case NKind::FAT32:
        next = qFromLittleEndian<quint32>(item) & CLUSTER_MASK;
        break;
    }
    return next >= end ? std::nullopt : std::optional(next);
}

std::vector<NExtent> NFatParser::GetExtents(quint32 firstCluster, quint64 size) const
{
    std::vector<NExtent> extents;
    std::optional<quint32> cluster = firstCluster;
    quint64 left = size;
    while(left > 0)
    {
        if(!cluster || *cluster < FIRST_CLUSTER || *cluster - FIRST_CLUSTER >= this->layout.clusterCount)
        {
            ThrowDamaged();
        }
        const quint64 offset = this->start + this->layout.dataOffset + (*cluster - FIRST_CLUSTER) * this->layout.clusterSize;
        const quint64 partSize = std::min(left, this->layout.clusterSize);
        if(!extents.empty() && extents.back().offset + extents.back().size == offset)
        {
            extents.back().size += partSize;
        }
        else
        {
            extents.push_back({ offset, partSize });
        }
        left -= partSize;
        if(left > 0)
        {
            cluster = GetNextCluster(*cluster);
        }
    }
    return extents;
}

QByteArray NFatParser::ReadDirectoryData(quint32 firstCluster) const
{
    quint64 size = 0;
    std::optional<quint32> cluster = firstCluster;
    while(cluster && size < MAX_DIRECTORY_SIZE)
    {
        size += this->layout.clusterSize;
        cluster = GetNextCluster(*cluster);
    }
    if(cluster)
    {
        ThrowDamaged(); // a loop
    }
    QByteArray data;
    for(const NExtent& extent : GetExtents(firstCluster, size))
    {
        data += this->file->ReadBlock(extent.offset, extent.size);
    }
    return data;
}

QString NFatParser::GetShortName(const QByteArray& item)
{
    constexpr qsizetype BASE_SIZE = 8;
    constexpr qsizetype ENDING_SIZE = 3;
    constexpr qsizetype CASE_POS = 12;
    constexpr quint8 LOWERCASE_BASE = 0x08;
    constexpr quint8 LOWERCASE_ENDING = 0x10;
    constexpr char ESCAPED_FIRST = 0x05; // stands for 0xE5, which marks deleted files
    const auto trim = [](QByteArray text)
    {
        while(text.endsWith(' '))
        {
            text.chop(1);
        }
        return text;
    };
    QByteArray base = trim(item.first(BASE_SIZE));
    const QByteArray ending = trim(item.sliced(BASE_SIZE, ENDING_SIZE));
    if(base.startsWith(ESCAPED_FIRST))
    {
        base[0] = '\xE5';
    }
    const quint8 caseFlags = static_cast<quint8>(item.at(CASE_POS));
    QString name = NNameDecoder::Decode(base, 0, NNameDecoder::MS_DOS);
    if((caseFlags & LOWERCASE_BASE) != 0)
    {
        name = name.toLower();
    }
    if(!ending.isEmpty())
    {
        const QString endingText = NNameDecoder::Decode(ending, 0, NNameDecoder::MS_DOS);
        name += QLatin1Char('.') + ((caseFlags & LOWERCASE_ENDING) != 0 ? endingText.toLower() : endingText);
    }
    return name;
}

void NFatParser::ReadDirectory(NPackedReader& reader, const QByteArray& data, const QString& prefix, int depth)
{
    constexpr qsizetype NAME_SIZE = 11;
    constexpr char DELETED = '\xE5';
    constexpr quint64 HIGH_CLUSTER_OFFSET = 20;
    if(depth > MAX_DEPTH)
    {
        ThrowDamaged();
    }
    NLongName longName;
    for(qsizetype offset = 0; offset + ITEM_SIZE <= data.size() && data.at(offset) != '\0'; offset += ITEM_SIZE)
    {
        const QByteArray item = data.sliced(offset, ITEM_SIZE);
        const quint8 attributes = static_cast<quint8>(item.at(NAME_SIZE));
        if(item.at(0) == DELETED)
        {
            longName.Clear();
            continue;
        }
        if((attributes & ATTRIBUTE_LONG_NAME) == ATTRIBUTE_LONG_NAME)
        {
            longName.Add(item);
            continue;
        }
        const QString fullName = longName.Take(item.first(NAME_SIZE));
        if((attributes & ATTRIBUTE_VOLUME) != 0 || item.at(0) == '.')
        {
            continue; // the name of the disk, or the folder itself and the one above it
        }

        NByteParser parser(item);
        parser.Seek(HIGH_CLUSTER_OFFSET);
        const quint32 highCluster = parser.ReadLe16();
        const quint32 time = parser.ReadLe16();
        const quint32 date = parser.ReadLe16();
        quint32 cluster = parser.ReadLe16();
        const quint32 size = parser.ReadLe32();
        if(this->layout.kind == NKind::FAT32)
        {
            cluster |= highCluster << 16;
        }
        NArchiveEntry entry;
        entry.path = prefix + (fullName.isEmpty() ? GetShortName(item) : fullName);
        entry.modified = NTimeDecoder::FromDos((date << 16) | time);
        entry.isDirectory = (attributes & ATTRIBUTE_DIRECTORY) != 0;
        if(entry.isDirectory)
        {
            const QString childPrefix = entry.path + QLatin1Char('/');
            reader.AddEntry(std::move(entry));
            if(cluster == 0)
            {
                continue;
            }
            if(this->visited.contains(cluster))
            {
                ThrowDamaged();
            }
            this->visited.insert(cluster);
            ReadDirectory(reader, ReadDirectoryData(cluster), childPrefix, depth + 1);
        }
        else if(size == 0)
        {
            reader.AddEntry(std::move(entry));
        }
        else
        {
            entry.size = size;
            reader.AddFile(std::move(entry), size, std::nullopt, [file = this->file, extents = GetExtents(cluster, size)]
                           {
                               NSourcePtr source = std::make_unique<NFileSource>(file, extents);
                               return source;
                           });
        }
    }
}

void NFatParser::AddTo(NPackedReader& reader, const QString& prefix)
{
    QByteArray root;
    if(this->layout.kind == NKind::FAT32)
    {
        root = ReadDirectoryData(this->layout.rootCluster);
    }
    else
    {
        root = this->file->ReadBlock(this->start + this->layout.rootOffset, this->layout.rootSize);
    }
    ReadDirectory(reader, root, prefix, 0);
}

}
