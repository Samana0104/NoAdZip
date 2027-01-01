#include "NXfsFolder.h"

#include "NCrc32c.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 INNER_SIZE = 336; // of an inode
constexpr quint32 HEADER_SIZE = 64;
constexpr quint32 UNIT = 8;
constexpr quint32 HASH_SIZE = 8;
constexpr quint64 TREE_START = (32ULL << 30) / NXfsFolder::BLOCK_SIZE;
constexpr quint64 FREE_START = (64ULL << 30) / NXfsFolder::BLOCK_SIZE;
constexpr quint32 FREE_ITEMS = (NXfsFolder::BLOCK_SIZE - HEADER_SIZE) / sizeof(quint16);
constexpr quint32 TREE_ITEMS = (NXfsFolder::BLOCK_SIZE - HEADER_SIZE) / HASH_SIZE;

[[nodiscard]] constexpr quint32 AlignUp(quint32 value, quint32 unit)
{
    return (value + unit - 1) / unit * unit;
}

void SetSum(std::vector<quint8>& block, size_t place)
{
    const quint32 sum = NCrc32c::Update(0, block.data(), block.size());
    qToLittleEndian(sum, block.data() + place);
}

}

NXfsFolder::NXfsFolder(quint64 inode, quint64 parent, std::vector<NItem> newItems)
    : inode(inode)
    , items(std::move(newItems))
{
    this->items.insert(this->items.begin(), { { QByteArrayLiteral("."), inode, NKind::FOLDER }, { QByteArrayLiteral(".."), parent, NKind::FOLDER } });
    if(!GetInner().isEmpty())
    {
        return;
    }
    // A single block has a count and all hashes at its end.
    const quint32 tailSize = static_cast<quint32>(std::min<size_t>(this->items.size() + 1, BLOCK_SIZE)) * HASH_SIZE;
    if(tailSize + HEADER_SIZE < BLOCK_SIZE)
    {
        PlaceItems(BLOCK_SIZE - tailSize);
        this->isSingle = this->starts.size() == 1;
    }
    if(!this->isSingle)
    {
        PlaceItems(BLOCK_SIZE);
    }
    for(size_t index = 0; index < this->items.size(); index++)
    {
        this->hashes.push_back({ GetHash(this->items[index].name), this->places[index] / UNIT });
    }
    std::ranges::sort(this->hashes, {}, [](const NHash& item)
                      {
                          return std::pair(item.hash, item.place);
                      });
    if(!this->isSingle)
    {
        MakeTree();
    }
}

// The number of the folder itself is not stored in the inode.
QByteArray NXfsFolder::GetInner() const
{
    constexpr size_t MAX_ITEMS = 128;
    constexpr quint64 MAX_SMALL = std::numeric_limits<quint32>::max();
    if(this->items.size() > MAX_ITEMS)
    {
        return {};
    }
    const auto largeCount = std::ranges::count_if(this->items | std::views::drop(1), [](const NItem& item)
                                                  {
                                                      return item.inode > MAX_SMALL;
                                                  });
    NByteBuilder out;
    const auto addNumber = [&out, largeCount](quint64 number)
    {
        if(largeCount > 0)
        {
            out.AddBe(number);
        }
        else
        {
            out.AddBe(static_cast<quint32>(number));
        }
    };
    out.AddU8(static_cast<quint8>(this->items.size() - 2));
    out.AddU8(static_cast<quint8>(largeCount));
    addNumber(this->items[1].inode);
    // Where the names would be in a block
    quint32 place = HEADER_SIZE + GetItemSize(this->items[0].name) + GetItemSize(this->items[1].name);
    for(const NItem& item : this->items | std::views::drop(2))
    {
        out.AddU8(static_cast<quint8>(item.name.size()));
        out.AddBe(static_cast<quint16>(place));
        out.AddBytes(item.name);
        out.AddU8(static_cast<quint8>(item.kind));
        addNumber(item.inode);
        place += GetItemSize(item.name);
    }
    return out.GetBytes().size() <= INNER_SIZE ? QByteArray(out.GetBytes()) : QByteArray();
}

quint32 NXfsFolder::GetItemSize(const QByteArray& name)
{
    constexpr quint32 FIXED_SIZE = 12; // number, size, kind, and place
    const quint32 size = AlignUp(FIXED_SIZE + static_cast<quint32>(name.size()), UNIT);
    return size;
}

quint32 NXfsFolder::GetHash(const QByteArray& name)
{
    constexpr int SHIFT = 7;
    constexpr qsizetype STEP = 4;
    quint32 hash = 0;
    for(qsizetype start = 0; start < name.size(); start += STEP)
    {
        const qsizetype count = std::min(name.size() - start, STEP);
        quint32 part = 0;
        for(qsizetype index = 0; index < count; index++)
        {
            part ^= quint32{ static_cast<quint8>(name.at(start + index)) } << (SHIFT * static_cast<int>(count - index - 1));
        }
        hash = part ^ std::rotl(hash, SHIFT * static_cast<int>(count));
    }
    return hash;
}

void NXfsFolder::PlaceItems(quint32 blockEnd)
{
    this->starts = { 0 };
    this->places.clear();
    this->blockEnds.clear();
    quint32 position = HEADER_SIZE;
    for(size_t index = 0; index < this->items.size(); index++)
    {
        const quint32 size = GetItemSize(this->items[index].name);
        if(position + size > blockEnd)
        {
            this->blockEnds.push_back(position);
            this->starts.push_back(index);
            position = HEADER_SIZE;
        }
        this->places.push_back(static_cast<quint32>(this->starts.size() - 1) * BLOCK_SIZE + position);
        position += size;
    }
    this->blockEnds.push_back(position);
}

void NXfsFolder::MakeTree()
{
    const quint64 dataBlocks = this->starts.size();
    std::vector<std::vector<NTreeBlock>> levels;
    std::vector<NHash> children = this->hashes;
    const bool isLeaf = HEADER_SIZE + this->hashes.size() * HASH_SIZE + dataBlocks * sizeof(quint16) + sizeof(quint32) <= BLOCK_SIZE;
    this->freeBlocks = isLeaf ? 0 : static_cast<quint32>((dataBlocks + FREE_ITEMS - 1) / FREE_ITEMS);
    while(levels.empty() || levels.back().size() > 1)
    {
        const size_t blocks = (children.size() + TREE_ITEMS - 1) / TREE_ITEMS;
        std::vector<NTreeBlock> level(blocks);
        for(size_t index = 0; index < blocks; index++)
        {
            // All blocks of a level are equally full.
            level[index].level = static_cast<quint32>(levels.size());
            level[index].items.assign(children.begin() + static_cast<ptrdiff_t>(children.size() * index / blocks), children.begin() + static_cast<ptrdiff_t>(children.size() * (index + 1) / blocks));
        }
        children.clear();
        for(const NTreeBlock& block : level)
        {
            children.push_back({ block.items.back().hash, 0 });
        }
        levels.push_back(std::move(level));
    }
    quint32 number = 0;
    for(size_t depth = levels.size(); depth-- > 0;)
    {
        std::vector<NTreeBlock>& level = levels[depth];
        const quint32 first = number;
        for(NTreeBlock& block : level)
        {
            block.number = number++;
            block.previous = block.number > first ? static_cast<quint32>(TREE_START) + block.number - 1 : 0;
            block.next = block.number + 1 < first + level.size() ? static_cast<quint32>(TREE_START) + block.number + 1 : 0;
        }
        if(depth + 1 < levels.size())
        {
            quint32 child = first;
            for(NTreeBlock& parent : levels[depth + 1])
            {
                for(NHash& item : parent.items)
                {
                    item.place = static_cast<quint32>(TREE_START) + child++;
                }
            }
        }
    }
    for(std::vector<NTreeBlock>& level : levels | std::views::reverse)
    {
        std::ranges::move(level, std::back_inserter(this->tree));
    }
}

std::vector<NXfsFolder::NPart> NXfsFolder::GetParts() const
{
    std::vector<NPart> parts{ { 0, static_cast<quint32>(this->starts.size()) } };
    if(!this->tree.empty())
    {
        parts.push_back({ TREE_START, static_cast<quint32>(this->tree.size()) });
    }
    if(this->freeBlocks > 0)
    {
        parts.push_back({ FREE_START, this->freeBlocks });
    }
    return parts;
}

std::vector<quint8> NXfsFolder::MakeBlocks(const QByteArray& volume, const NFindBlock& find) const
{
    std::vector<quint8> blocks;
    const auto add = [&blocks](const std::vector<quint8>& block)
    {
        blocks.insert(blocks.end(), block.begin(), block.end());
    };
    for(size_t index = 0; index < this->starts.size(); index++)
    {
        add(MakeDataBlock(index, volume, find(index)));
    }
    for(const NTreeBlock& block : this->tree)
    {
        add(MakeTreeBlock(block, volume, find(TREE_START + block.number)));
    }
    for(quint32 index = 0; index < this->freeBlocks; index++)
    {
        add(MakeFreeBlock(index, volume, find(FREE_START + index)));
    }
    return blocks;
}

// Most blocks say where they are and what they belong to.
void NXfsFolder::AddIdentity(NByteBuilder& out, const QByteArray& volume, quint64 sector, quint64 inode)
{
    out.AddLe(quint32{ 0 }); // the sum
    out.AddBe(sector);
    out.AddBe(quint64{ 0 }); // the place in the log
    out.AddBytes(volume);
    out.AddBe(inode);
}

std::vector<quint8> NXfsFolder::MakeDataBlock(size_t index, const QByteArray& volume, quint64 sector) const
{
    constexpr size_t SUM_PLACE = 4;
    constexpr quint16 IS_FREE = 0xFFFF;
    const quint32 freeStart = this->blockEnds[index];
    const quint32 freeEnd = this->isSingle ? BLOCK_SIZE - static_cast<quint32>(this->items.size() + 1) * HASH_SIZE : BLOCK_SIZE;
    NByteBuilder out;
    out.AddBytes(this->isSingle ? QByteArrayLiteral("XDB3") : QByteArrayLiteral("XDD3"));
    AddIdentity(out, volume, sector, this->inode);
    out.AddBe(static_cast<quint16>(freeEnd > freeStart ? freeStart : 0)); // the largest free part
    out.AddBe(static_cast<quint16>(freeEnd - freeStart));
    out.AddBytes(std::vector<quint8>(HEADER_SIZE - out.GetBytes().size()));
    const size_t end = index + 1 < this->starts.size() ? this->starts[index + 1] : this->items.size();
    for(size_t item = this->starts[index]; item < end; item++)
    {
        const NItem& entry = this->items[item];
        const size_t start = out.GetBytes().size();
        out.AddBe(entry.inode);
        out.AddU8(static_cast<quint8>(entry.name.size()));
        out.AddBytes(entry.name);
        out.AddU8(static_cast<quint8>(entry.kind));
        const size_t used = out.GetBytes().size() - start;
        out.AddBytes(std::vector<quint8>(GetItemSize(entry.name) - used - sizeof(quint16)));
        out.AddBe(static_cast<quint16>(start));
    }
    if(freeEnd > freeStart)
    {
        out.AddBe(IS_FREE);
        out.AddBe(static_cast<quint16>(freeEnd - freeStart));
        out.AddBytes(std::vector<quint8>(freeEnd - sizeof(quint16) - out.GetBytes().size()));
        out.AddBe(static_cast<quint16>(freeStart));
    }
    if(this->isSingle)
    {
        for(const NHash& item : this->hashes)
        {
            out.AddBe(item.hash);
            out.AddBe(item.place);
        }
        out.AddBe(static_cast<quint32>(this->hashes.size()));
        out.AddBe(quint32{ 0 }); // removed ones
    }
    std::vector<quint8> block = out.GetBytes();
    SetSum(block, SUM_PLACE);
    return block;
}

std::vector<quint8> NXfsFolder::MakeTreeBlock(const NTreeBlock& block, const QByteArray& volume, quint64 sector) const
{
    constexpr quint16 LEAF_MAGIC = 0x3DF1; // the only one, which has the list of the free space too
    constexpr quint16 LOW_MAGIC = 0x3DFF;
    constexpr quint16 NODE_MAGIC = 0x3EBE;
    constexpr size_t SUM_PLACE = 12;
    const bool isLeaf = this->freeBlocks == 0;
    NByteBuilder out;
    out.AddBe(block.next);
    out.AddBe(block.previous);
    out.AddBe(block.level > 0 ? NODE_MAGIC : isLeaf ? LEAF_MAGIC
                                                    : LOW_MAGIC);
    out.AddBe(quint16{ 0 });
    AddIdentity(out, volume, sector, this->inode);
    out.AddBe(static_cast<quint16>(block.items.size()));
    out.AddBe(static_cast<quint16>(block.level)); // in the lowest level, how many were removed
    out.AddBe(quint32{ 0 });
    for(const NHash& item : block.items)
    {
        out.AddBe(item.hash);
        out.AddBe(item.place);
    }
    std::vector<quint8> bytes = out.GetBytes();
    bytes.resize(BLOCK_SIZE);
    if(isLeaf)
    {
        size_t place = BLOCK_SIZE - sizeof(quint32);
        qToBigEndian(static_cast<quint32>(this->blockEnds.size()), bytes.data() + place);
        for(const quint32 end : this->blockEnds | std::views::reverse)
        {
            place -= sizeof(quint16);
            qToBigEndian(static_cast<quint16>(BLOCK_SIZE - end), bytes.data() + place);
        }
    }
    SetSum(bytes, SUM_PLACE);
    return bytes;
}

std::vector<quint8> NXfsFolder::MakeFreeBlock(quint32 index, const QByteArray& volume, quint64 sector) const
{
    constexpr size_t SUM_PLACE = 4;
    const size_t first = size_t{ index } * FREE_ITEMS;
    const size_t count = std::min<size_t>(this->blockEnds.size() - first, FREE_ITEMS);
    NByteBuilder out;
    out.AddBytes(QByteArrayLiteral("XDF3"));
    AddIdentity(out, volume, sector, this->inode);
    out.AddBe(static_cast<quint32>(first));
    out.AddBe(static_cast<quint32>(count));
    out.AddBe(static_cast<quint32>(count));
    out.AddBe(quint32{ 0 });
    for(size_t block = first; block < first + count; block++)
    {
        out.AddBe(static_cast<quint16>(BLOCK_SIZE - this->blockEnds[block]));
    }
    std::vector<quint8> bytes = out.GetBytes();
    bytes.resize(BLOCK_SIZE);
    SetSum(bytes, SUM_PLACE);
    return bytes;
}

}
