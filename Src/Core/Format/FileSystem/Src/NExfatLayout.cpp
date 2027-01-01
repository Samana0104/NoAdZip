#include "NExfatLayout.h"

#include <QRandomGenerator>

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 SECTOR_SIZE = 512;
constexpr quint32 FIRST_CLUSTER = 2;
constexpr quint32 TABLE_SECTOR = 128;
constexpr quint32 BOOT_SECTORS = 12; // and the same again as a copy
constexpr quint64 ITEM_SIZE = 32;
constexpr qsizetype NAME_LETTERS = 15; // in each item
constexpr quint16 IS_DIRECTORY = 0x10;
constexpr quint16 IS_CHANGED = 0x20;

[[nodiscard]] quint64 DivideUp(quint64 value, quint64 unit)
{
    return (value + unit - 1) / unit;
}

template <typename TSum>
[[nodiscard]] TSum AddToSum(TSum sum, quint8 value)
{
    return static_cast<TSum>(std::rotr(sum, 1) + value);
}

// The number of items that describe a file
[[nodiscard]] quint64 CountItems(const QString& name)
{
    constexpr quint64 HEADER_ITEMS = 2;
    return HEADER_ITEMS + DivideUp(static_cast<quint64>(name.size()), NAME_LETTERS);
}

struct NTime
{
    quint32 value = 0;
    quint8 hundredths = 0;
};

[[nodiscard]] NTime MakeTime(const QDateTime& time)
{
    constexpr int FIRST_YEAR = 1980;
    constexpr int LAST_YEAR = 2107;
    constexpr int STEP_MILLISECONDS = 10;
    constexpr int SECOND_STEPS = 100;
    const QDateTime utc = time.toUTC();
    const QDate date = utc.date();
    NTime result{ (1U << 21) | (1U << 16), 0 }; // the first day of 1980
    if(utc.isValid() && date.year() >= FIRST_YEAR && date.year() <= LAST_YEAR)
    {
        const QTime clock = utc.time();
        const int day = ((date.year() - FIRST_YEAR) << 9) | (date.month() << 5) | date.day();
        const int second = (clock.hour() << 11) | (clock.minute() << 5) | (clock.second() / 2);
        result.value = (static_cast<quint32>(day) << 16) | static_cast<quint32>(second);
        result.hundredths = static_cast<quint8>(clock.second() % 2 * SECOND_STEPS + clock.msec() / STEP_MILLISECONDS);
    }
    return result;
}

}

NExfatLayout::NExfatLayout(const QList<NPackItem>& items, quint64 size)
    : tree(items)
    , places(tree.GetNodes().size())
{
    CheckNames();
    SetGeometry(size);
    AddBoot();
    AddTable();
    std::vector<quint8> bits(static_cast<size_t>(this->bitmap.size));
    for(quint64 cluster = 0; cluster < this->usedClusters; cluster++)
    {
        bits[static_cast<size_t>(cluster / 8)] |= static_cast<quint8>(1 << cluster % 8);
    }
    AddPadded(bits);
    AddPadded(this->letters.GetTable());
    for(const std::unique_ptr<NPackNode>& node : this->tree.GetNodes())
    {
        if(node->IsDirectory())
        {
            AddPadded(MakeFolder(*node));
        }
    }
    for(const std::unique_ptr<NPackNode>& node : this->tree.GetNodes())
    {
        if(!node->IsDirectory())
        {
            this->layout.AddFile(*node->item);
            this->layout.Align(this->clusterSize);
        }
    }
    this->layout.AddZeros(this->sectorCount * SECTOR_SIZE - this->layout.GetSize());
}

const NPackLayout& NExfatLayout::GetLayout() const
{
    return this->layout;
}

void NExfatLayout::CheckNames() const
{
    constexpr qsizetype MAX_NAME_SIZE = 255;
    for(const std::unique_ptr<NPackNode>& node : this->tree.GetNodes())
    {
        if(node->item && node->item->IsLink())
        {
            ThrowUnsupported(QStringLiteral("exFAT: ") + node->item->path);
        }
        QSet<QString> names;
        for(const NPackNode* child : node->children)
        {
            const bool isForbidden = std::ranges::any_of(child->name, [](QChar letter)
                                                         {
                                                             return letter.unicode() < 0x20 || QLatin1StringView("\"*:<>?\\|").contains(letter);
                                                         });
            const QString upper = this->letters.Convert(child->name);
            if(isForbidden || child->name.size() > MAX_NAME_SIZE || names.contains(upper))
            {
                ThrowUnsupported(child->item->path);
            }
            names.insert(upper);
        }
    }
}

quint64 NExfatLayout::CountClusters(quint64 bytes) const
{
    const quint64 count = DivideUp(bytes, this->clusterSize);
    return count;
}

quint64 NExfatLayout::GetFolderSize(const NPackNode& node)
{
    constexpr quint64 ROOT_ITEMS = 2; // for the table of the used clusters, and for the letters
    quint64 items = node.parent ? 0 : ROOT_ITEMS;
    for(const NPackNode* child : node.children)
    {
        items += CountItems(child->name);
    }
    return std::max(items, quint64{ 1 }) * ITEM_SIZE;
}

quint64 NExfatLayout::SetPlaces()
{
    constexpr quint64 MAX_FOLDER_SIZE = 256ULL * 1024 * 1024;
    quint64 next = 0;
    const auto take = [this, &next](quint64 bytes)
    {
        const NPlace place{ bytes > 0 ? static_cast<quint32>(next + FIRST_CLUSTER) : 0, bytes };
        next += CountClusters(bytes);
        return place;
    };
    this->bitmap = take(DivideUp(this->clusterCount, 8));
    this->letterTable = take(this->letters.GetTable().size());
    for(const bool isForFolders : { true, false })
    {
        for(const std::unique_ptr<NPackNode>& node : this->tree.GetNodes())
        {
            if(node->IsDirectory() == isForFolders)
            {
                const quint64 size = isForFolders ? GetFolderSize(*node) : node->item->size;
                if(isForFolders && size > MAX_FOLDER_SIZE)
                {
                    throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
                }
                this->places[node->index] = take(isForFolders ? CountClusters(size) * this->clusterSize : size);
            }
        }
    }
    return next;
}

void NExfatLayout::SetGeometry(quint64 size)
{
    struct NStep
    {
        quint64 maxSize;
        quint32 shift;
    };
    // The sizes that Windows uses. The last one is enough for everything.
    constexpr std::array<NStep, 3> STEPS{ { { 256ULL << 20, 3 }, { 32ULL << 30, 6 }, { std::numeric_limits<quint64>::max(), 8 } } };
    constexpr quint64 MIN_SIZE = 1024 * 1024;
    constexpr quint64 MAX_CLUSTERS = 0xFFFFFFF5;
    for(const NStep& step : STEPS)
    {
        this->clusterShift = step.shift;
        this->clusterSize = SECTOR_SIZE << step.shift;
        const auto setTable = [this, &step](quint64 clusters)
        {
            const quint64 alignment = quint64{ 1 } << step.shift;
            this->tableSectors = static_cast<quint32>(DivideUp((clusters + FIRST_CLUSTER) * sizeof(quint32), SECTOR_SIZE));
            this->dataSector = static_cast<quint32>(DivideUp(TABLE_SECTOR + this->tableSectors, alignment) * alignment);
        };
        const quint64 wantedSectors = std::max(size, MIN_SIZE) / SECTOR_SIZE;
        quint64 clusters = wantedSectors >> step.shift;
        setTable(std::min(clusters, MAX_CLUSTERS));
        clusters = (wantedSectors - std::min<quint64>(this->dataSector, wantedSectors)) >> step.shift;
        quint64 needed = 0;
        // The table of the used clusters needs clusters too.
        do
        {
            clusters = std::max(clusters, needed);
            if(clusters > MAX_CLUSTERS)
            {
                throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
            }
            this->clusterCount = static_cast<quint32>(clusters);
            needed = SetPlaces();
        } while(needed > clusters);
        this->usedClusters = needed;
        if(this->dataSector + (clusters << step.shift) > wantedSectors)
        {
            setTable(clusters);
        }
        this->sectorCount = std::max(wantedSectors, this->dataSector + (clusters << step.shift));
        if(this->sectorCount * SECTOR_SIZE <= step.maxSize)
        {
            return;
        }
    }
}

void NExfatLayout::AddBoot()
{
    constexpr std::array<quint8, 11> START{ 0xEB, 0x76, 0x90, 'E', 'X', 'F', 'A', 'T', ' ', ' ', ' ' };
    constexpr size_t NUMBERS_PLACE = 64;
    constexpr size_t SIGNATURE_PLACE = 510;
    constexpr quint16 VERSION = 0x0100;
    constexpr quint8 SECTOR_SHIFT = 9;
    constexpr quint8 DRIVE = 0x80;
    constexpr quint64 PERCENT = 100;
    constexpr quint32 FIRST_EXTRA = 1;
    constexpr quint32 LAST_EXTRA = 8;
    constexpr std::array<size_t, 3> NOT_IN_SUM{ 106, 107, 112 }; // can change at any time
    NByteBuilder boot;
    boot.AddBytes(START);
    boot.Pad(NUMBERS_PLACE);
    boot.AddLe(quint64{ 0 }); // the start on the disk
    boot.AddLe(this->sectorCount);
    boot.AddLe(TABLE_SECTOR);
    boot.AddLe(this->tableSectors);
    boot.AddLe(this->dataSector);
    boot.AddLe(this->clusterCount);
    boot.AddLe(this->places[this->tree.GetRoot().index].cluster);
    boot.AddLe(QRandomGenerator::global()->generate());
    boot.AddLe(VERSION);
    boot.AddLe(quint16{ 0 });
    boot.AddU8(SECTOR_SHIFT);
    boot.AddU8(static_cast<quint8>(this->clusterShift));
    boot.AddU8(1); // tables
    boot.AddU8(DRIVE);
    boot.AddU8(static_cast<quint8>(this->usedClusters * PERCENT / this->clusterCount));
    boot.Pad(SECTOR_SIZE);
    boot.SetBytes(SIGNATURE_PLACE, std::array<quint8, 2>{ 0x55, 0xAA });
    for(quint32 sector = FIRST_EXTRA; sector <= LAST_EXTRA; sector++)
    {
        boot.AddBytes(std::vector<quint8>(SECTOR_SIZE - sizeof(quint32)));
        boot.AddLe(0xAA550000U);
    }
    boot.AddBytes(std::vector<quint8>((BOOT_SECTORS - 1) * SECTOR_SIZE - boot.GetBytes().size()));
    quint32 sum = 0;
    for(size_t index = 0; index < boot.GetBytes().size(); index++)
    {
        if(std::ranges::find(NOT_IN_SUM, index) == NOT_IN_SUM.end())
        {
            sum = AddToSum(sum, boot.GetBytes()[index]);
        }
    }
    for(size_t index = 0; index < SECTOR_SIZE / sizeof(quint32); index++)
    {
        boot.AddLe(sum);
    }
    this->layout.AddData(boot.GetBytes());
    this->layout.AddData(boot.GetBytes());
    this->layout.AddZeros(TABLE_SECTOR * SECTOR_SIZE - this->layout.GetSize());
}

// Only what has no place for a mark that its clusters follow each other needs the table.
void NExfatLayout::AddTable()
{
    constexpr quint32 MEDIA = 0xFFFFFFF8;
    constexpr quint32 LAST = 0xFFFFFFFF;
    NByteBuilder table;
    table.AddLe(MEDIA);
    table.AddLe(LAST);
    for(const NPlace& place : { this->bitmap, this->letterTable, this->places[this->tree.GetRoot().index] })
    {
        const quint64 count = CountClusters(place.size);
        for(quint64 index = 1; index <= count; index++)
        {
            table.AddLe(index == count ? LAST : place.cluster + static_cast<quint32>(index));
        }
    }
    this->layout.AddData(table.GetBytes());
    this->layout.AddZeros(this->dataSector * SECTOR_SIZE - this->layout.GetSize());
}

void NExfatLayout::AddPadded(const std::vector<quint8>& data)
{
    this->layout.AddData(data);
    this->layout.AddZeros(CountClusters(data.size()) * this->clusterSize - data.size());
}

std::vector<quint8> NExfatLayout::MakeFolder(const NPackNode& node) const
{
    constexpr quint8 BITMAP_ITEM = 0x81;
    constexpr quint8 LETTERS_ITEM = 0x82;
    constexpr size_t PLACE_START = 20;
    NByteBuilder list;
    if(!node.parent)
    {
        quint32 sum = 0;
        for(const quint8 value : this->letters.GetTable())
        {
            sum = AddToSum(sum, value);
        }
        list.AddU8(BITMAP_ITEM);
        list.AddBytes(std::vector<quint8>(PLACE_START - 1));
        list.AddLe(this->bitmap.cluster);
        list.AddLe(this->bitmap.size);
        list.AddU8(LETTERS_ITEM);
        list.AddBytes(std::vector<quint8>(3));
        list.AddLe(sum);
        list.AddBytes(std::vector<quint8>(PLACE_START - 2 * sizeof(quint32)));
        list.AddLe(this->letterTable.cluster);
        list.AddLe(this->letterTable.size);
    }
    for(const NPackNode* child : node.children)
    {
        AddItems(list, *child);
    }
    std::vector<quint8> bytes = list.GetBytes();
    bytes.resize(static_cast<size_t>(this->places[node.index].size));
    return bytes;
}

void NExfatLayout::AddItems(NByteBuilder& list, const NPackNode& node) const
{
    constexpr quint8 FILE_ITEM = 0x85;
    constexpr quint8 STREAM_ITEM = 0xC0;
    constexpr quint8 NAME_ITEM = 0xC1;
    constexpr quint8 CAN_HAVE_DATA = 1;
    constexpr quint8 IS_IN_ORDER = 2;
    constexpr quint8 IS_UTC = 0x80;
    constexpr size_t SUM_PLACE = 2;
    const NTime time = MakeTime(node.item->modified);
    const NPlace& place = this->places[node.index];
    NByteBuilder name;
    for(const QChar letter : this->letters.Convert(node.name))
    {
        name.AddLe(quint16{ letter.unicode() });
    }
    quint16 hash = 0;
    for(const quint8 value : name.GetBytes())
    {
        hash = AddToSum(hash, value);
    }

    NByteBuilder items;
    items.AddU8(FILE_ITEM);
    items.AddU8(static_cast<quint8>(CountItems(node.name) - 1));
    items.AddLe(quint16{ 0 }); // the sum, which comes later
    items.AddLe(node.IsDirectory() ? IS_DIRECTORY : IS_CHANGED);
    items.AddLe(quint16{ 0 });
    items.AddLe(time.value); // created, changed, read
    items.AddLe(time.value);
    items.AddLe(time.value);
    items.AddU8(time.hundredths);
    items.AddU8(time.hundredths);
    items.AddU8(IS_UTC);
    items.AddU8(IS_UTC);
    items.AddU8(IS_UTC);
    items.Pad(ITEM_SIZE);
    items.AddU8(STREAM_ITEM);
    items.AddU8(place.size > 0 ? CAN_HAVE_DATA | IS_IN_ORDER : CAN_HAVE_DATA);
    items.AddU8(0);
    items.AddU8(static_cast<quint8>(node.name.size()));
    items.AddLe(hash);
    items.AddLe(quint16{ 0 });
    items.AddLe(place.size); // of what was written
    items.AddLe(quint32{ 0 });
    items.AddLe(place.cluster);
    items.AddLe(place.size);
    for(qsizetype start = 0; start < node.name.size(); start += NAME_LETTERS)
    {
        items.AddU8(NAME_ITEM);
        items.AddU8(0);
        for(const QChar letter : node.name.mid(start, NAME_LETTERS))
        {
            items.AddLe(quint16{ letter.unicode() });
        }
        items.Pad(ITEM_SIZE);
    }
    quint16 sum = 0;
    for(size_t index = 0; index < items.GetBytes().size(); index++)
    {
        if(index != SUM_PLACE && index != SUM_PLACE + 1)
        {
            sum = AddToSum(sum, items.GetBytes()[index]);
        }
    }
    items.SetBytes(SUM_PLACE, std::array<quint8, 2>{ static_cast<quint8>(sum & 0xFF), static_cast<quint8>(sum >> 8) });
    list.AddBytes(items.GetBytes());
}

}
