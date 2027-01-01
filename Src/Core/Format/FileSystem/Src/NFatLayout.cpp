#include "NFatLayout.h"

#include "NArchiveError.h"
#include "NShortNames.h"
#include "NTimeEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 ENTRY_SIZE = 32;
constexpr quint32 TABLE_COUNT = 2;
constexpr quint32 FIRST_CLUSTER = 2;
constexpr quint32 MIN_FAT16_CLUSTERS = 4085;
constexpr quint32 MIN_FAT32_CLUSTERS = 65525;
constexpr quint32 RESERVED_FOR_FAT32 = 32;
constexpr size_t LONG_NAME_LETTERS = 13; // in each entry
constexpr quint8 ATTRIBUTE_FOLDER = 0x10;
constexpr quint8 ATTRIBUTE_ARCHIVE = 0x20;
constexpr quint8 ATTRIBUTE_LONG_NAME = 0x0F;

quint8 GetNameSum(const QByteArray& shortName)
{
    quint8 sum = 0;
    for(const char letter : shortName)
    {
        sum = static_cast<quint8>(std::rotr(sum, 1) + static_cast<quint8>(letter));
    }
    return sum;
}

}

quint32 NFatLayout::NGeometry::GetFirstDataSector() const
{
    const quint32 rootSectors = (this->rootEntries * ENTRY_SIZE + SECTOR_SIZE - 1) / SECTOR_SIZE;
    return this->reservedSectors + TABLE_COUNT * this->tableSectors + rootSectors;
}

quint32 NFatLayout::NGeometry::GetClusterCount() const
{
    return (this->sectorCount - GetFirstDataSector()) / this->clusterSectors;
}

quint32 NFatLayout::NGeometry::GetClusterSize() const
{
    return this->clusterSectors * SECTOR_SIZE;
}

NFatLayout::NFatLayout(const QList<NPackItem>& items, const NOptions& options)
    : tree(items)
    , folders(tree.GetNodes().size())
    , clusters(tree.GetNodes().size())
{
    SetNames();
    SetGeometry(options);
    SetClusters();
    AddBootSectors(options);
    AddTables();
    // The top folder, then all other folders, then the files. This is the order of the clusters.
    for(const std::unique_ptr<NPackNode>& node : this->tree.GetNodes())
    {
        if(node->IsDirectory())
        {
            AddFolder(*node);
        }
    }
    const quint64 clusterSize = this->geometry.GetClusterSize();
    for(const std::unique_ptr<NPackNode>& node : this->tree.GetNodes())
    {
        if(!node->IsDirectory())
        {
            this->layout.AddFile(*node->item);
            this->layout.AddZeros((clusterSize - node->item->size % clusterSize) % clusterSize);
        }
    }
    this->layout.AddZeros(quint64{ this->geometry.sectorCount } * SECTOR_SIZE - this->layout.GetSize());
}

const NPackLayout& NFatLayout::GetLayout() const
{
    return this->layout;
}

bool NFatLayout::IsFat32() const
{
    return this->geometry.kind == NKind::FAT32;
}

void NFatLayout::SetNames()
{
    constexpr qsizetype MAX_NAME_LENGTH = 255;
    constexpr quint64 DOTS_SIZE = 2 * ENTRY_SIZE;
    constexpr quint64 MAX_FOLDER_SIZE = quint64{ 65536 } * ENTRY_SIZE;
    for(const std::unique_ptr<NPackNode>& node : this->tree.GetNodes())
    {
        if(!node->IsDirectory())
        {
            if(node->item->IsLink())
            {
                ThrowUnsupported(QStringLiteral("FAT: ") + node->item->path);
            }
            if(node->item->size > std::numeric_limits<quint32>::max())
            {
                throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
            }
            continue;
        }
        NFolder& folder = this->folders[node->index];
        folder.size = node->parent ? DOTS_SIZE : 0;
        NShortNames shortNames;
        for(const NPackNode* child : node->children)
        {
            QString name = child->name;
            for(QChar& letter : name)
            {
                const bool isForbidden = letter.unicode() < 0x20 || QLatin1StringView("\"*:<>?\\|").contains(letter);
                letter = isForbidden ? QLatin1Char('_') : letter;
            }
            const NShortNames::NName shortName = shortNames.Add(name);
            folder.shortNames.push_back(shortName.letters);
            std::vector<quint16>& longName = folder.longNames.emplace_back();
            if(name.size() > MAX_NAME_LENGTH)
            {
                ThrowUnsupported(child->item->path);
            }
            if(!shortName.isSame)
            {
                std::ranges::transform(name, std::back_inserter(longName), [](QChar letter)
                                       {
                                           return static_cast<quint16>(letter.unicode());
                                       });
            }
            folder.size += ENTRY_SIZE * (1 + (longName.size() + LONG_NAME_LETTERS - 1) / LONG_NAME_LETTERS);
        }
        if(folder.size > MAX_FOLDER_SIZE)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
    }
}

std::vector<NFatLayout::NGeometry> NFatLayout::GetFloppies()
{
    // 720 KB, 1.44 MB, and 2.88 MB, as all drives expect them
    const std::vector<NGeometry> floppies{
        { NKind::FAT12, 1440, 2, 1, 3, 112, 0xF9, 9, 2 },
        { NKind::FAT12, 2880, 1, 1, 9, 224, 0xF0, 18, 2 },
        { NKind::FAT12, 5760, 2, 1, 9, 240, 0xF0, 36, 2 },
    };
    return floppies;
}

NFatLayout::NGeometry NFatLayout::MakeGeometry(quint64 sectorCount)
{
    constexpr quint64 MAX_FAT16_SECTORS = 512ULL * 1024 * 1024 / SECTOR_SIZE;
    constexpr quint32 MIN_CLUSTER_SECTORS = 4;
    constexpr quint32 MAX_CLUSTER_SECTORS = 64;
    constexpr quint64 SAFE_FAT16_CLUSTERS = 65000;
    constexpr quint64 SAFE_FAT32_CLUSTERS = 2 * 1024 * 1024; // more would make the tables slow to read
    constexpr quint32 ROOT_ENTRIES = 512;
    if(sectorCount > std::numeric_limits<quint32>::max())
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    NGeometry geometry;
    geometry.sectorCount = static_cast<quint32>(sectorCount);
    const bool isLarge = sectorCount > MAX_FAT16_SECTORS;
    geometry.kind = isLarge ? NKind::FAT32 : NKind::FAT16;
    geometry.reservedSectors = isLarge ? RESERVED_FOR_FAT32 : 1;
    geometry.rootEntries = isLarge ? 0 : ROOT_ENTRIES;
    geometry.clusterSectors = isLarge ? MIN_CLUSTER_SECTORS * 2 : MIN_CLUSTER_SECTORS;
    const quint64 maxClusters = isLarge ? SAFE_FAT32_CLUSTERS : SAFE_FAT16_CLUSTERS;
    while(sectorCount / geometry.clusterSectors > maxClusters && geometry.clusterSectors < MAX_CLUSTER_SECTORS)
    {
        geometry.clusterSectors *= 2;
    }
    const quint64 itemSize = isLarge ? sizeof(quint32) : sizeof(quint16);
    geometry.tableSectors = static_cast<quint32>(((sectorCount / geometry.clusterSectors + FIRST_CLUSTER) * itemSize + SECTOR_SIZE - 1) / SECTOR_SIZE);
    return geometry;
}

quint64 NFatLayout::GetSize(const NPackNode& node) const
{
    return node.IsDirectory() ? this->folders[node.index].size : node.item->size;
}

bool NFatLayout::Fits(const NGeometry& candidate) const
{
    const quint64 clusterSize = candidate.GetClusterSize();
    quint64 needed = 0;
    for(const std::unique_ptr<NPackNode>& node : this->tree.GetNodes())
    {
        const bool isFixedRoot = !node->parent && candidate.kind != NKind::FAT32;
        needed += isFixedRoot ? 0 : (GetSize(*node) + clusterSize - 1) / clusterSize;
    }
    const bool hasRootSpace = candidate.kind == NKind::FAT32 || this->folders.front().size <= quint64{ candidate.rootEntries } * ENTRY_SIZE;
    return hasRootSpace && needed + 1 <= candidate.GetClusterCount(); // An empty top folder also needs a cluster.
}

void NFatLayout::SetGeometry(const NOptions& options)
{
    if(options.canBeFloppy && options.size == 0)
    {
        for(const NGeometry& floppy : GetFloppies())
        {
            if(Fits(floppy))
            {
                this->geometry = floppy;
                return;
            }
        }
    }
    constexpr quint64 MIN_SECTORS = 16 * 1024 * 1024 / SECTOR_SIZE; // Smaller ones would have too few clusters for FAT16.
    constexpr quint64 STEP = 1024 * 1024 / SECTOR_SIZE;
    constexpr quint64 GROWTH_SHARE = 64;
    quint64 total = 0;
    for(const std::unique_ptr<NPackNode>& node : this->tree.GetNodes())
    {
        total += GetSize(*node);
    }
    quint64 sectorCount = std::max({ MIN_SECTORS, options.size / SECTOR_SIZE, total / SECTOR_SIZE });
    sectorCount = (sectorCount + STEP - 1) / STEP * STEP;
    this->geometry = MakeGeometry(sectorCount);
    while(!Fits(this->geometry))
    {
        sectorCount += std::max(STEP, sectorCount / GROWTH_SHARE / STEP * STEP);
        const bool isRootFull = this->geometry.kind != NKind::FAT32 && this->folders.front().size > quint64{ this->geometry.rootEntries } * ENTRY_SIZE;
        this->geometry = MakeGeometry(sectorCount);
        if(isRootFull && this->geometry.kind != NKind::FAT32)
        {
            // There is no limit, but this is what the entries need.
            constexpr quint64 ENTRY_STEP = SECTOR_SIZE / ENTRY_SIZE;
            this->geometry.rootEntries = static_cast<quint32>((this->folders.front().size / ENTRY_SIZE + ENTRY_STEP - 1) / ENTRY_STEP * ENTRY_STEP);
        }
    }
    const quint32 clusterCount = this->geometry.GetClusterCount();
    const bool isRight = this->geometry.kind == NKind::FAT32 ? clusterCount >= MIN_FAT32_CLUSTERS : clusterCount >= MIN_FAT16_CLUSTERS && clusterCount < MIN_FAT32_CLUSTERS;
    if(!isRight || this->geometry.rootEntries > std::numeric_limits<quint16>::max())
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
}

void NFatLayout::SetClusters()
{
    const quint64 clusterSize = this->geometry.GetClusterSize();
    quint32 next = FIRST_CLUSTER;
    const auto take = [&](const NPackNode& node, quint64 size)
    {
        const quint32 count = static_cast<quint32>((size + clusterSize - 1) / clusterSize);
        this->clusters[node.index] = count > 0 ? next : 0;
        next += count;
    };
    for(const bool isForFolders : { true, false })
    {
        for(const std::unique_ptr<NPackNode>& node : this->tree.GetNodes())
        {
            if(node->IsDirectory() != isForFolders)
            {
                continue;
            }
            const bool isFixedRoot = !node->parent && this->geometry.kind != NKind::FAT32;
            const quint64 size = isFixedRoot ? 0 : node->parent ? GetSize(*node)
                                                                : std::max<quint64>(GetSize(*node), 1);
            take(*node, size);
        }
    }
    this->usedClusters = next - FIRST_CLUSTER;
}

void NFatLayout::AddBootSectors(const NOptions& options)
{
    constexpr quint8 FIRST_DRIVE = 0x80;
    constexpr quint8 HAS_LABEL = 0x29;
    constexpr quint16 INFO_SECTOR = 1;
    constexpr quint16 BACKUP_SECTOR = 6;
    constexpr size_t END_POS = SECTOR_SIZE - 2;
    const bool isFat32 = IsFat32();
    const bool isSmall = this->geometry.sectorCount <= std::numeric_limits<quint16>::max();
    const auto makeEnd = [](NByteBuilder& sector)
    {
        sector.AddBytes(std::vector<quint8>(END_POS - sector.GetBytes().size()));
        sector.AddLe(quint16{ 0xAA55 });
    };
    NByteBuilder boot;
    boot.AddBytes(QByteArray("\xEB\x58\x90", 3)); // a jump behind this table
    boot.AddBytes(QByteArrayLiteral("MSDOS5.0"));
    boot.AddLe(static_cast<quint16>(SECTOR_SIZE));
    boot.AddU8(static_cast<quint8>(this->geometry.clusterSectors));
    boot.AddLe(static_cast<quint16>(this->geometry.reservedSectors));
    boot.AddU8(TABLE_COUNT);
    boot.AddLe(static_cast<quint16>(this->geometry.rootEntries));
    boot.AddLe(static_cast<quint16>(isSmall ? this->geometry.sectorCount : 0));
    boot.AddU8(this->geometry.media);
    boot.AddLe(static_cast<quint16>(isFat32 ? 0 : this->geometry.tableSectors));
    boot.AddLe(this->geometry.trackSectors);
    boot.AddLe(this->geometry.headCount);
    boot.AddLe(static_cast<quint32>(options.start / SECTOR_SIZE));
    boot.AddLe(isSmall ? 0 : this->geometry.sectorCount);
    if(isFat32)
    {
        boot.AddLe(this->geometry.tableSectors);
        boot.AddLe(quint32{ 0 }); // flags and version
        boot.AddLe(this->clusters.front());
        boot.AddLe(INFO_SECTOR);
        boot.AddLe(BACKUP_SECTOR);
        boot.AddBytes(std::vector<quint8>(12));
    }
    boot.AddU8(this->geometry.kind == NKind::FAT12 ? 0 : FIRST_DRIVE);
    boot.AddU8(0);
    boot.AddU8(HAS_LABEL);
    boot.AddLe(static_cast<quint32>(NTimeEncoder::ToUnix(QDateTime::currentDateTimeUtc()))); // a number to tell disks apart
    boot.AddBytes(QByteArrayLiteral("NO NAME    "));
    boot.AddBytes(isFat32 ? QByteArrayLiteral("FAT32   ") : this->geometry.kind == NKind::FAT16 ? QByteArrayLiteral("FAT16   ")
                                                                                                : QByteArrayLiteral("FAT12   "));
    makeEnd(boot);
    this->layout.AddData(boot.GetBytes());
    if(isFat32)
    {
        constexpr size_t MIDDLE_POS = 484;
        NByteBuilder info;
        info.AddBytes(QByteArrayLiteral("RRaA"));
        info.AddBytes(std::vector<quint8>(MIDDLE_POS - info.GetBytes().size()));
        info.AddBytes(QByteArrayLiteral("rrAa"));
        info.AddLe(this->geometry.GetClusterCount() - this->usedClusters);
        info.AddLe(this->usedClusters + FIRST_CLUSTER);
        makeEnd(info);
        this->layout.AddData(info.GetBytes());
        this->layout.AddZeros((BACKUP_SECTOR - 2) * SECTOR_SIZE);
        this->layout.AddData(boot.GetBytes());
        this->layout.AddData(info.GetBytes());
        this->layout.AddZeros((RESERVED_FOR_FAT32 - BACKUP_SECTOR - 2) * SECTOR_SIZE);
    }
}

void NFatLayout::AddTables()
{
    constexpr quint32 END_OF_CHAIN = 0x0FFFFFFF;
    constexpr quint32 FIRST_ITEM = 0x0FFFFF00;
    std::vector<quint32> items(this->usedClusters + FIRST_CLUSTER);
    items[0] = FIRST_ITEM | this->geometry.media;
    items[1] = END_OF_CHAIN;
    for(quint32 cluster = FIRST_CLUSTER; cluster < items.size(); cluster++)
    {
        items[cluster] = cluster + 1;
    }
    const quint64 clusterSize = this->geometry.GetClusterSize();
    for(const std::unique_ptr<NPackNode>& node : this->tree.GetNodes())
    {
        const quint32 first = this->clusters[node->index];
        if(first != 0)
        {
            const quint64 size = std::max<quint64>(GetSize(*node), 1);
            items[first + static_cast<quint32>((size + clusterSize - 1) / clusterSize) - 1] = END_OF_CHAIN;
        }
    }
    NByteBuilder table;
    if(this->geometry.kind == NKind::FAT12)
    {
        constexpr quint32 MASK = 0xFFF;
        for(size_t index = 0; index < items.size(); index += 2)
        {
            const quint32 pair = (items[index] & MASK) | (index + 1 < items.size() ? (items[index + 1] & MASK) << 12 : 0);
            table.AddU8(static_cast<quint8>(pair));
            table.AddU8(static_cast<quint8>(pair >> 8));
            table.AddU8(static_cast<quint8>(pair >> 16));
        }
    }
    else
    {
        for(const quint32 item : items)
        {
            if(this->geometry.kind == NKind::FAT16)
            {
                table.AddLe(static_cast<quint16>(item));
            }
            else
            {
                table.AddLe(item);
            }
        }
    }
    for(quint32 copy = 0; copy < TABLE_COUNT; copy++)
    {
        this->layout.AddData(table.GetBytes());
        this->layout.AddZeros(quint64{ this->geometry.tableSectors } * SECTOR_SIZE - table.GetBytes().size());
    }
}

void NFatLayout::AddLongName(NByteBuilder& list, const std::vector<quint16>& name, const QByteArray& shortName)
{
    constexpr quint8 LAST_PART = 0x40;
    constexpr quint16 UNUSED = 0xFFFF;
    const quint8 sum = GetNameSum(shortName);
    const size_t partCount = (name.size() + LONG_NAME_LETTERS - 1) / LONG_NAME_LETTERS;
    for(size_t part = partCount; part > 0; part--)
    {
        const auto addLetters = [&](size_t start, size_t count)
        {
            for(size_t index = start; index < start + count; index++)
            {
                const size_t pos = (part - 1) * LONG_NAME_LETTERS + index;
                list.AddLe(pos < name.size() ? name[pos] : pos == name.size() ? quint16{ 0 }
                                                                              : UNUSED);
            }
        };
        list.AddU8(static_cast<quint8>(part | (part == partCount ? LAST_PART : 0)));
        addLetters(0, 5);
        list.AddU8(ATTRIBUTE_LONG_NAME);
        list.AddU8(0);
        list.AddU8(sum);
        addLetters(5, 6);
        list.AddLe(quint16{ 0 });
        addLetters(11, 2);
    }
}

void NFatLayout::AddEntry(NByteBuilder& list, const QByteArray& shortName, const NPackNode& node, bool isParentLink) const
{
    // Links to the top folder have cluster 0, also in FAT32.
    const quint32 cluster = isParentLink && !node.parent ? 0 : this->clusters[node.index];
    const quint32 time = node.item ? NTimeEncoder::ToDos(node.item->modified) : 0;
    list.AddBytes(shortName);
    list.AddU8(node.IsDirectory() ? ATTRIBUTE_FOLDER : ATTRIBUTE_ARCHIVE);
    list.AddLe(quint16{ 0 });
    list.AddLe(time);                             // created
    list.AddLe(static_cast<quint16>(time >> 16)); // last read
    list.AddLe(static_cast<quint16>(cluster >> 16));
    list.AddLe(time);
    list.AddLe(static_cast<quint16>(cluster));
    list.AddLe(node.IsDirectory() ? quint32{ 0 } : static_cast<quint32>(node.item->size));
}

void NFatLayout::AddFolder(const NPackNode& node)
{
    const NFolder& folder = this->folders[node.index];
    NByteBuilder list;
    if(node.parent)
    {
        AddEntry(list, QByteArrayLiteral(".          "), node, false);
        AddEntry(list, QByteArrayLiteral("..         "), *node.parent, true);
    }
    for(size_t index = 0; index < node.children.size(); index++)
    {
        AddLongName(list, folder.longNames[index], folder.shortNames[index]);
        AddEntry(list, folder.shortNames[index], *node.children[index], false);
    }
    const bool isFixedRoot = !node.parent && this->geometry.kind != NKind::FAT32;
    const quint64 unit = isFixedRoot ? quint64{ this->geometry.rootEntries } * ENTRY_SIZE : this->geometry.GetClusterSize();
    const quint64 size = list.GetBytes().size();
    const quint64 needed = std::max<quint64>((size + unit - 1) / unit, 1) * unit;
    this->layout.AddData(list.GetBytes());
    this->layout.AddZeros(needed - size);
}

}
