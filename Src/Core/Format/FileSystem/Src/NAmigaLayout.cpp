#include "NAmigaLayout.h"

#include <QTimeZone>

#include "NAmigaVolume.h"
#include "NArchiveError.h"
#include "NByteBuilder.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 BLOCK_SIZE = static_cast<quint32>(NAmigaVolume::BLOCK_SIZE);
constexpr quint32 TABLE_ITEMS = static_cast<quint32>(NAmigaVolume::TABLE_ITEMS);
constexpr quint32 BOOT_BLOCKS = 2;
constexpr quint32 CYLINDER_BLOCKS = 32; // Emulators cut a hard disk to whole cylinders of this size.
constexpr quint32 TYPE_HEADER = 2;
constexpr quint32 TYPE_LIST = 16;
constexpr quint32 MAP_ITEMS = BLOCK_SIZE / 4 - 1; // in a block of the map, after its sum
constexpr quint32 ROOT_MAPS = 25;                 // that the root knows. Others are in lists.
constexpr size_t SUM_POS = 20;
constexpr size_t DATE_POS = 420;
constexpr size_t NAME_POS = 432;

[[nodiscard]] quint32 DivideUp(const quint64 value, const quint64 unit)
{
    return static_cast<quint32>((value + unit - 1) / unit);
}

// Makes all words of the block 0 together.
void SetSum(std::vector<quint8>& block, const size_t pos)
{
    quint32 sum = 0;
    for(size_t index = 0; index < block.size(); index += sizeof(quint32))
    {
        sum += qFromBigEndian<quint32>(block.data() + index);
    }
    qToBigEndian(0U - sum, block.data() + pos);
}

void SetWord(std::vector<quint8>& block, const size_t pos, const quint32 value)
{
    qToBigEndian(value, block.data() + pos);
}

void SetTime(std::vector<quint8>& block, const size_t pos, const QDateTime& time)
{
    constexpr int TICKS = 50; // in a second
    const QDateTime local = time.isValid() ? time.toLocalTime() : NAmigaVolume::GetFirstDay();
    const qint64 days = std::max<qint64>(NAmigaVolume::GetFirstDay().date().daysTo(local.date()), 0);
    SetWord(block, pos, static_cast<quint32>(days));
    SetWord(block, pos + 4, static_cast<quint32>(local.time().hour() * 60 + local.time().minute()));
    SetWord(block, pos + 8, static_cast<quint32>(local.time().second() * TICKS));
}

void SetName(std::vector<quint8>& block, const QByteArray& name)
{
    block[NAME_POS] = static_cast<quint8>(name.size());
    std::ranges::copy(name, block.begin() + NAME_POS + 1);
}

[[nodiscard]] QByteArray EncodeName(const NPackItem& item, const QString& name)
{
    constexpr qsizetype MAX_NAME = 30;
    const bool isPossible = name.size() <= MAX_NAME && std::ranges::all_of(name, [](const QChar letter)
                                                                           {
                                                                               return letter.unicode() >= 0x20 && letter.unicode() <= 0xFF && letter != QLatin1Char(':');
                                                                           });
    if(!isPossible || item.IsLink())
    {
        ThrowUnsupported(QStringLiteral("Amiga: ") + item.path);
    }
    return name.toLatin1();
}

}

NAmigaLayout::NAmigaLayout(const QList<NPackItem>& items, const quint64 size)
    : tree(items)
    , places(tree.GetNodes().size())
    , names(places.size())
    , nextWithSameHash(places.size())
{
    constexpr std::array<quint32, 2> FLOPPIES{ 1760, 3520 };
    constexpr quint64 MAX_BLOCKS = 4ULL * 1024 * 1024 * 1024 / BLOCK_SIZE;
    quint64 needed = BOOT_BLOCKS + 1;
    for(const std::unique_ptr<NPackNode>& node : this->tree.GetNodes())
    {
        if(!node->item)
        {
            continue;
        }
        this->names[node->index] = EncodeName(*node->item, node->name);
        const quint32 dataBlocks = node->IsDirectory() ? 0 : DivideUp(node->item->size, BLOCK_SIZE);
        needed += 1 + dataBlocks + (dataBlocks > TABLE_ITEMS ? DivideUp(dataBlocks - TABLE_ITEMS, TABLE_ITEMS) : 0);
    }
    const auto getTotal = [&needed](const quint32 count)
    {
        return needed + CountMapBlocks(count);
    };
    const auto floppy = std::ranges::find_if(FLOPPIES, [&](const quint32 count)
                                             {
                                                 return size <= quint64{ count } * BLOCK_SIZE && getTotal(count) <= count;
                                             });
    quint64 blocks = floppy != FLOPPIES.end() ? *floppy : quint64{ DivideUp(std::max<quint64>(size / BLOCK_SIZE, needed + needed / 64), CYLINDER_BLOCKS) } * CYLINDER_BLOCKS;
    if(blocks > MAX_BLOCKS)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    while(getTotal(static_cast<quint32>(blocks)) > blocks)
    {
        blocks++;
    }
    this->blockCount = static_cast<quint32>(blocks);
    this->rootBlock = (this->blockCount + 1) / 2;
    this->reservedEnd = this->rootBlock + 1 + CountMapBlocks(this->blockCount);
    if(this->reservedEnd > this->blockCount)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    SetPlaces();

    std::vector<quint8> boot(size_t{ BOOT_BLOCKS } * BLOCK_SIZE);
    std::ranges::copy(QByteArrayLiteral("DOS\1"), boot.begin()); // the fast file system
    this->layout.AddData(boot);
    for(const std::unique_ptr<NPackNode>& node : this->tree.GetNodes())
    {
        if(node->item)
        {
            AddNode(*node);
        }
    }
    this->layout.AddZeros(this->layout.GetSize() <= quint64{ this->rootBlock } * BLOCK_SIZE ? quint64{ this->rootBlock } * BLOCK_SIZE - this->layout.GetSize() : 0);
    AddReserved();
    this->layout.AddZeros(quint64{ this->blockCount } * BLOCK_SIZE - this->layout.GetSize());
}

const NPackLayout& NAmigaLayout::GetLayout() const
{
    return this->layout;
}

quint32 NAmigaLayout::CountMapBlocks(const quint32 blockCount)
{
    const quint32 maps = DivideUp(blockCount - BOOT_BLOCKS, MAP_ITEMS * 32);
    const quint32 lists = maps > ROOT_MAPS ? DivideUp(maps - ROOT_MAPS, MAP_ITEMS) : 0;
    return maps + lists;
}

quint32 NAmigaLayout::TakeBlock()
{
    if(this->nextBlock == this->rootBlock)
    {
        this->nextBlock = this->reservedEnd;
    }
    const quint32 block = this->nextBlock;
    this->nextBlock++;
    return block;
}

void NAmigaLayout::SetPlaces()
{
    this->nextBlock = BOOT_BLOCKS;
    for(const std::unique_ptr<NPackNode>& node : this->tree.GetNodes())
    {
        NPlace& place = this->places[node->index];
        if(!node->item)
        {
            place.header = this->rootBlock;
            continue;
        }
        place.header = TakeBlock();
        const quint32 count = node->IsDirectory() ? 0 : DivideUp(node->item->size, BLOCK_SIZE);
        for(quint32 index = TABLE_ITEMS; index < count; index += TABLE_ITEMS)
        {
            place.lists.push_back(TakeBlock());
        }
        for(quint32 index = 0; index < count; index++)
        {
            place.data.push_back(TakeBlock());
        }
    }
    // Names with the same hash are in a chain that goes up.
    for(const std::unique_ptr<NPackNode>& folder : this->tree.GetNodes())
    {
        std::map<quint32, const NPackNode*> last;
        for(const NPackNode* const node : folder->children)
        {
            const quint32 hash = NAmigaVolume::GetHash(this->names[node->index], false);
            const auto before = last.find(hash);
            if(before != last.end())
            {
                this->nextWithSameHash[before->second->index] = this->places[node->index].header;
            }
            last[hash] = node;
        }
    }
}

void NAmigaLayout::AddBlock(const std::vector<quint8>& block)
{
    AddReserved();
    this->layout.AddData(block);
}

void NAmigaLayout::AddReserved()
{
    if(this->layout.GetSize() == quint64{ this->rootBlock } * BLOCK_SIZE)
    {
        AddRoot();
        AddMap();
    }
}

void NAmigaLayout::AddNode(const NPackNode& node)
{
    const NPlace& place = this->places[node.index];
    AddBlock(MakeHeader(node));
    for(size_t index = 0; index < place.lists.size(); index++)
    {
        constexpr qint32 KIND_FILE = -3;
        std::vector<quint8> list(BLOCK_SIZE);
        const size_t first = (index + 1) * TABLE_ITEMS;
        const size_t count = std::min<size_t>(place.data.size() - first, TABLE_ITEMS);
        SetWord(list, 0, TYPE_LIST);
        SetWord(list, 4, place.lists[index]);
        SetWord(list, 8, static_cast<quint32>(count));
        for(size_t item = 0; item < count; item++)
        {
            SetWord(list, 24 + (TABLE_ITEMS - 1 - item) * 4, place.data[first + item]);
        }
        SetWord(list, 500, place.header);
        SetWord(list, 504, index + 1 < place.lists.size() ? place.lists[index + 1] : 0);
        SetWord(list, 508, static_cast<quint32>(KIND_FILE));
        SetSum(list, SUM_POS);
        AddBlock(list);
    }
    AddData(node);
}

void NAmigaLayout::AddData(const NPackNode& node)
{
    const NPlace& place = this->places[node.index];
    size_t index = 0;
    while(index < place.data.size())
    {
        AddReserved();
        size_t count = 1;
        while(index + count < place.data.size() && place.data[index + count] == place.data[index] + count)
        {
            count++;
        }
        const quint64 offset = quint64{ index } * BLOCK_SIZE;
        const quint64 partSize = std::min(quint64{ count } * BLOCK_SIZE, node.item->size - offset);
        this->layout.AddPart(*node.item, offset, partSize);
        this->layout.Align(BLOCK_SIZE);
        index += count;
    }
}

std::vector<quint8> NAmigaLayout::MakeTable(const NPackNode& node) const
{
    std::vector<quint8> block(BLOCK_SIZE);
    SetWord(block, 0, TYPE_HEADER);
    for(const NPackNode* const child : node.children)
    {
        const size_t pos = 24 + size_t{ NAmigaVolume::GetHash(this->names[child->index], false) } * 4;
        if(qFromBigEndian<quint32>(block.data() + pos) == 0)
        {
            SetWord(block, pos, this->places[child->index].header);
        }
    }
    return block;
}

std::vector<quint8> NAmigaLayout::MakeHeader(const NPackNode& node) const
{
    constexpr quint32 KIND_FOLDER = 2;
    constexpr qint32 KIND_FILE = -3;
    const NPlace& place = this->places[node.index];
    std::vector<quint8> block = MakeTable(node);
    SetWord(block, 4, place.header);
    if(!node.IsDirectory())
    {
        const size_t count = std::min<size_t>(place.data.size(), TABLE_ITEMS);
        SetWord(block, 8, static_cast<quint32>(count));
        SetWord(block, 16, place.data.empty() ? 0 : place.data.front());
        for(size_t item = 0; item < count; item++)
        {
            SetWord(block, 24 + (TABLE_ITEMS - 1 - item) * 4, place.data[item]);
        }
        SetWord(block, 324, static_cast<quint32>(node.item->size));
        SetWord(block, 504, place.lists.empty() ? 0 : place.lists.front());
    }
    SetTime(block, DATE_POS, node.item->modified);
    SetName(block, this->names[node.index]);
    SetWord(block, 496, this->nextWithSameHash[node.index]);
    SetWord(block, 500, this->places[node.parent->index].header);
    SetWord(block, 508, node.IsDirectory() ? KIND_FOLDER : static_cast<quint32>(KIND_FILE));
    SetSum(block, SUM_POS);
    return block;
}

void NAmigaLayout::AddRoot()
{
    const quint32 maps = DivideUp(this->blockCount - BOOT_BLOCKS, MAP_ITEMS * 32);
    std::vector<quint8> block = MakeTable(this->tree.GetRoot());
    SetWord(block, 12, TABLE_ITEMS);
    SetWord(block, 312, std::numeric_limits<quint32>::max()); // The map is complete.
    for(quint32 index = 0; index < std::min(maps, ROOT_MAPS); index++)
    {
        SetWord(block, 316 + size_t{ index } * 4, this->rootBlock + 1 + index);
    }
    SetWord(block, 416, maps > ROOT_MAPS ? this->rootBlock + 1 + maps : 0);
    const QDateTime now = QDateTime::currentDateTime();
    SetTime(block, DATE_POS, now);
    SetName(block, QByteArrayLiteral("NoAdZip"));
    SetTime(block, 472, now);
    SetTime(block, 484, now);
    SetWord(block, 508, 1); // root
    SetSum(block, SUM_POS);
    this->layout.AddData(block);
}

// One bit for each block after the two for booting, which is 1 if it is free
void NAmigaLayout::AddMap()
{
    const quint32 maps = DivideUp(this->blockCount - BOOT_BLOCKS, MAP_ITEMS * 32);
    for(quint32 index = 0; index < maps; index++)
    {
        std::vector<quint8> block(BLOCK_SIZE);
        for(quint32 item = 0; item < MAP_ITEMS; item++)
        {
            quint32 bits = 0;
            for(quint32 bit = 0; bit < 32; bit++)
            {
                const quint64 number = BOOT_BLOCKS + (quint64{ index } * MAP_ITEMS + item) * 32 + bit;
                const bool isUsed = number < this->nextBlock || (number >= this->rootBlock && number < this->reservedEnd) || number >= this->blockCount;
                bits |= isUsed ? 0 : 1U << bit;
            }
            SetWord(block, 4 + size_t{ item } * 4, bits);
        }
        SetSum(block, 0);
        this->layout.AddData(block);
    }
    const quint32 first = this->rootBlock + 1;
    quint32 number = first + maps;
    for(quint32 map = ROOT_MAPS; map < maps; map += MAP_ITEMS)
    {
        std::vector<quint8> block(BLOCK_SIZE);
        for(quint32 item = 0; item < MAP_ITEMS && map + item < maps; item++)
        {
            SetWord(block, size_t{ item } * 4, first + map + item);
        }
        number++;
        SetWord(block, BLOCK_SIZE - 4, map + MAP_ITEMS < maps ? number : 0);
        this->layout.AddData(block);
    }
}

}
