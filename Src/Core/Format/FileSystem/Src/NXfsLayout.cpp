#include "NXfsLayout.h"

#include <QUuid>

#include "NArchiveError.h"
#include "NCrc32c.h"
#include "NUnixNode.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 BLOCK_SIZE = NXfsFolder::BLOCK_SIZE;
constexpr quint64 SECTOR_SIZE = 512;
constexpr quint64 BLOCK_SECTORS = BLOCK_SIZE / SECTOR_SIZE;
constexpr quint64 INODE_SIZE = 512;
constexpr quint64 BLOCK_INODES = BLOCK_SIZE / INODE_SIZE;
constexpr quint64 INODE_HEADER = 176;
constexpr quint64 INNER_SIZE = INODE_SIZE - INODE_HEADER;
constexpr quint64 CHUNK_INODES = 64;
constexpr quint64 CHUNK_BLOCKS = CHUNK_INODES / BLOCK_INODES;

constexpr quint64 HEADER_BLOCKS = 8; // states, the roots of three trees, and some spare blocks
constexpr quint64 FIRST_SPARE = 4;
constexpr quint32 SPARE_COUNT = 4;
constexpr quint32 POSITION_ROOT = 1; // of the free space by its place
constexpr quint32 SIZE_ROOT = 2;     // and by its size
constexpr quint32 INODE_ROOT = 3;

constexpr quint32 EMPTY = 0xFFFFFFFF;
constexpr size_t TREE_HEADER = 56;
constexpr size_t LEAF_ITEMS = (BLOCK_SIZE - TREE_HEADER) / 16;
constexpr size_t NODE_ITEMS = (BLOCK_SIZE - TREE_HEADER) / 8;
constexpr size_t MAX_EXTENTS = INNER_SIZE / 16;
constexpr quint64 KEPT = 8;            // free blocks of each group, which never gets completely full
constexpr quint64 RESERVED_INODES = 3; // the root, and two for real-time data

[[nodiscard]] constexpr quint64 DivideUp(quint64 value, quint64 unit)
{
    return (value + unit - 1) / unit;
}

void SetSum(std::vector<quint8>& data, size_t place)
{
    const quint32 sum = NCrc32c::Update(0, data.data(), data.size());
    qToLittleEndian(sum, data.data() + place);
}

}

NXfsLayout::NXfsLayout(const QList<NPackItem>& items, quint64 size)
    : tree(items)
    , id(QUuid::createUuid().toRfc4122())
    , inodes(tree.GetNodes().size())
    , inodeCount(inodes.size() + RESERVED_INODES - 1)
{
    SetGeometry(size);
    Write();
}

const NPackLayout& NXfsLayout::GetLayout() const
{
    return this->layout;
}

// The top folder is first, then the two special ones, and then the others.
quint64 NXfsLayout::GetNumberIndex(const NPackNode& node)
{
    return node.index == 0 ? 0 : node.index + RESERVED_INODES - 1;
}

quint64 NXfsLayout::GetNumber(quint64 index) const
{
    const quint64 chunk = index / CHUNK_INODES;
    const quint64 group = chunk / this->groupChunks;
    const quint64 block = GetInodeStart(group) + chunk % this->groupChunks * CHUNK_BLOCKS;
    return ((group << this->groupShift) + block) * BLOCK_INODES + index % CHUNK_INODES;
}

quint64 NXfsLayout::ToNumber(quint64 block) const
{
    return (block / this->groupBlocks << this->groupShift) + block % this->groupBlocks;
}

quint64 NXfsLayout::GetInodeStart(quint64 group) const
{
    return HEADER_BLOCKS + (group == this->logGroup ? this->logBlocks : 0);
}

quint64 NXfsLayout::CountChunks(quint64 group) const
{
    const quint64 chunks = DivideUp(this->inodeCount, CHUNK_INODES);
    return std::min(chunks - std::min(chunks, group * this->groupChunks), this->groupChunks);
}

// The root has its own place.
quint64 NXfsLayout::CountTreeBlocks(quint64 chunks)
{
    quint64 count = 0;
    quint64 level = DivideUp(chunks, LEAF_ITEMS);
    while(level > 1)
    {
        count += level;
        level = DivideUp(level, NODE_ITEMS);
    }
    return count;
}

quint64 NXfsLayout::GetDataStart(quint64 group) const
{
    const quint64 chunks = CountChunks(group);
    const quint64 start = GetInodeStart(group) + chunks * CHUNK_BLOCKS + CountTreeBlocks(chunks);
    return start;
}

// Files fill the groups from the first to the last, so what is free is at the end of a group.
quint64 NXfsLayout::GetFreeBlocks(quint64 group) const
{
    const quint64 start = group * this->groupBlocks;
    const quint64 used = std::clamp(this->next, start + GetDataStart(group), start + this->groupBlocks - KEPT);
    return start + this->groupBlocks - used;
}

quint32 NXfsLayout::CountFreeInodes(quint64 chunk) const
{
    const quint64 start = chunk * CHUNK_INODES;
    return static_cast<quint32>(CHUNK_INODES - std::min(this->inodeCount - start, CHUNK_INODES));
}

quint64 NXfsLayout::CountBlocks() const
{
    quint64 count = 0;
    for(const std::unique_ptr<NPackNode>& node : this->tree.GetNodes())
    {
        quint64 bytes = NUnixNode::GetDataSize(*node);
        for(const NPackNode* child : node->children)
        {
            constexpr qsizetype ITEM_SIZE = 32; // about, with its hash
            bytes += static_cast<quint64>(child->name.size() * 3 + ITEM_SIZE);
        }
        count += DivideUp(bytes, BLOCK_SIZE);
    }
    return count;
}

void NXfsLayout::SetGroups(quint64 blocks)
{
    constexpr quint64 MIN_GROUPS = 4;
    constexpr quint64 MAX_GROUP = (1ULL << 40) / BLOCK_SIZE - 1;
    constexpr quint64 MIN_GROUP = (16ULL << 20) / BLOCK_SIZE;
    constexpr quint64 MIN_LOG = 4096;
    constexpr quint64 MAX_LOG = 521728;
    constexpr quint64 LOG_SHARE = 2048;
    constexpr quint64 MIN_DATA = 64;
    const quint64 chunks = DivideUp(this->inodeCount, CHUNK_INODES);
    this->logBlocks = std::clamp(blocks / LOG_SHARE / BLOCK_SECTORS * BLOCK_SECTORS, MIN_LOG, MAX_LOG);
    this->groupCount = std::max(DivideUp(blocks, MAX_GROUP), MIN_GROUPS);
    this->logGroup = this->groupCount / 2;
    this->groupChunks = DivideUp(chunks, this->groupCount);
    const quint64 minBlocks = HEADER_BLOCKS + this->logBlocks + this->groupChunks * CHUNK_BLOCKS + CountTreeBlocks(this->groupChunks) + MIN_DATA;
    this->groupBlocks = std::max({ blocks / this->groupCount, MIN_GROUP, minBlocks });
    this->groupShift = std::bit_width(this->groupBlocks - 1);
    if(this->groupBlocks > MAX_GROUP)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
}

void NXfsLayout::SetGeometry(quint64 size)
{
    constexpr quint64 GROWTH = 16;
    quint64 blocks = std::max(size / BLOCK_SIZE, CountBlocks());
    SetGroups(blocks);
    while(!AllocateAll())
    {
        blocks = std::max(blocks, this->groupCount * this->groupBlocks) * (GROWTH + 1) / GROWTH;
        SetGroups(blocks);
    }
}

bool NXfsLayout::AllocateAll()
{
    constexpr quint64 MAX_LINK = 1024;
    this->next = GetDataStart(0);
    this->pieces.clear();
    for(const std::unique_ptr<NPackNode>& node : this->tree.GetNodes())
    {
        NInode& inode = this->inodes[node->index];
        inode = {};
        if(node->IsDirectory())
        {
            MakeFolder(*node);
            inode.inner = inode.folder->GetInner();
            inode.size = static_cast<quint64>(inode.inner.size());
            if(!inode.inner.isEmpty())
            {
                continue;
            }
            const std::vector<NXfsFolder::NPart> parts = inode.folder->GetParts();
            inode.size = quint64{ parts.front().count } * BLOCK_SIZE;
            for(const NXfsFolder::NPart& part : parts)
            {
                if(!Allocate(*node, part.first, part.count))
                {
                    return false;
                }
            }
            continue;
        }
        inode.size = NUnixNode::GetDataSize(*node);
        if(node->item->IsLink())
        {
            if(inode.size > MAX_LINK)
            {
                ThrowUnsupported(node->item->path);
            }
            inode.inner = inode.size <= INNER_SIZE ? node->item->linkTarget.toUtf8() : QByteArray();
        }
        if(inode.inner.isEmpty() && !Allocate(*node, 0, DivideUp(inode.size, BLOCK_SIZE)))
        {
            return false;
        }
    }
    return true;
}

bool NXfsLayout::Allocate(const NPackNode& node, quint64 first, quint64 count)
{
    constexpr quint64 MAX_COUNT = (1ULL << 21) - 1;
    NInode& inode = this->inodes[node.index];
    while(count > 0)
    {
        const quint64 group = this->next / this->groupBlocks;
        const quint64 end = (group + 1) * this->groupBlocks - KEPT;
        if(this->next >= end)
        {
            if(group + 1 == this->groupCount)
            {
                return false;
            }
            this->next = (group + 1) * this->groupBlocks + GetDataStart(group + 1);
            continue;
        }
        const NExtent extent{ first, this->next, static_cast<quint32>(std::min({ count, end - this->next, MAX_COUNT })) };
        if(inode.extents.size() == MAX_EXTENTS)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        quint64 dataOffset = 0;
        for(const NExtent& before : inode.extents)
        {
            dataOffset += before.count * BLOCK_SIZE;
        }
        inode.extents.push_back(extent);
        this->pieces.push_back({ &node, extent, dataOffset });
        this->next += extent.count;
        first += extent.count;
        count -= extent.count;
    }
    return true;
}

void NXfsLayout::MakeFolder(const NPackNode& node)
{
    std::vector<NXfsFolder::NItem> items;
    for(const NPackNode* child : node.children)
    {
        const NXfsFolder::NKind kind = child->IsDirectory() ? NXfsFolder::NKind::FOLDER : child->item->IsLink() ? NXfsFolder::NKind::LINK
                                                                                                                : NXfsFolder::NKind::FILE;
        items.push_back({ NUnixNode::GetName(*child), GetNumber(GetNumberIndex(*child)), kind });
    }
    const quint64 number = GetNumber(GetNumberIndex(node));
    this->inodes[node.index].folder = std::make_unique<NXfsFolder>(number, node.parent ? GetNumber(GetNumberIndex(*node.parent)) : number, std::move(items));
}

void NXfsLayout::Write()
{
    WriteGroup(0);
    quint64 group = 1;
    for(const NPiece& piece : this->pieces)
    {
        while(group * this->groupBlocks <= piece.extent.block)
        {
            WriteGroup(group++);
        }
        WriteUntil(piece.extent.block);
        WritePiece(piece);
    }
    while(group < this->groupCount)
    {
        WriteGroup(group++);
    }
    WriteUntil(this->groupCount * this->groupBlocks);
}

void NXfsLayout::WriteUntil(quint64 block)
{
    this->layout.AddZeros(block * BLOCK_SIZE - this->layout.GetSize());
}

void NXfsLayout::WritePiece(const NPiece& piece)
{
    const NInode& inode = this->inodes[piece.node->index];
    const quint64 bytes = quint64{ piece.extent.count } * BLOCK_SIZE;
    if(piece.node->IsDirectory())
    {
        if(piece.dataOffset == 0)
        {
            const auto find = [&inode](quint64 block)
            {
                const auto extent = std::ranges::find_if(inode.extents, [block](const NExtent& item)
                                                         {
                                                             return block >= item.first && block < item.first + item.count;
                                                         });
                return (extent->block + block - extent->first) * BLOCK_SECTORS;
            };
            this->folderBlocks = { { piece.node->index, QByteArray(inode.folder->MakeBlocks(this->id, find)) } };
        }
        this->layout.AddData(this->folderBlocks.value(piece.node->index).sliced(static_cast<qsizetype>(piece.dataOffset), static_cast<qsizetype>(bytes)));
        return;
    }
    if(!piece.node->item->IsLink())
    {
        this->layout.AddPart(*piece.node->item, piece.dataOffset, std::min(inode.size - piece.dataOffset, bytes));
        this->layout.Align(BLOCK_SIZE);
        return;
    }
    constexpr size_t SUM_PLACE = 12;
    const QByteArray target = piece.node->item->linkTarget.toUtf8();
    NByteBuilder out;
    out.AddBytes(QByteArrayLiteral("XSLM"));
    out.AddBe(quint32{ 0 }); // the offset
    out.AddBe(static_cast<quint32>(target.size()));
    out.AddBe(quint32{ 0 });
    out.AddBytes(this->id);
    out.AddBe(GetNumber(GetNumberIndex(*piece.node)));
    out.AddBe(piece.extent.block * BLOCK_SECTORS);
    out.AddBe(quint64{ 0 });
    out.AddBytes(target);
    std::vector<quint8> block = out.GetBytes();
    block.resize(BLOCK_SIZE);
    SetSum(block, SUM_PLACE);
    this->layout.AddData(block);
}

void NXfsLayout::WriteGroup(quint64 group)
{
    WriteUntil(group * this->groupBlocks);
    for(const std::vector<quint8>& sector : { MakeSuper(), MakeSpaceState(group), MakeInodeState(group), MakeSpareList(group) })
    {
        this->layout.AddData(sector);
    }
    this->layout.Align(BLOCK_SIZE);
    MakeInodeTree(group);
    WriteSpaceTree(group, QByteArrayLiteral("AB3B"));
    WriteSpaceTree(group, QByteArrayLiteral("AB3C"));
    this->layout.AddData(this->inodeTree.front());
    WriteUntil(group * this->groupBlocks + HEADER_BLOCKS);
    if(group == this->logGroup)
    {
        WriteLog();
    }
    WriteUntil(group * this->groupBlocks + GetInodeStart(group));
    WriteInodes(group);
    for(const std::vector<quint8>& block : this->inodeTree | std::views::drop(1))
    {
        this->layout.AddData(block);
    }
}

std::vector<quint8> NXfsLayout::MakeSuper() const
{
    constexpr quint16 VERSION = 0xB4A5;
    constexpr quint32 FEATURES = 0x18A;
    constexpr quint8 MAX_INODE_PERCENT = 25;
    constexpr quint32 INODE_ALIGNMENT = 4;
    constexpr quint32 HAS_KINDS = 1; // in folders
    constexpr size_t NAME_SIZE = 12;
    constexpr size_t SUM_PLACE = 224;
    quint64 freeBlocks = 0;
    for(quint64 group = 0; group < this->groupCount; group++)
    {
        freeBlocks += GetFreeBlocks(group) + SPARE_COUNT;
    }
    const quint64 allInodes = DivideUp(this->inodeCount, CHUNK_INODES) * CHUNK_INODES;
    NByteBuilder out;
    out.AddBytes(QByteArrayLiteral("XFSB"));
    out.AddBe(static_cast<quint32>(BLOCK_SIZE));
    out.AddBe(this->groupCount * this->groupBlocks);
    out.AddBe(quint64{ 0 }); // the real-time part
    out.AddBe(quint64{ 0 });
    out.AddBytes(this->id);
    out.AddBe((this->logGroup << this->groupShift) + HEADER_BLOCKS);
    for(quint64 index = 0; index < RESERVED_INODES; index++)
    {
        out.AddBe(GetNumber(index));
    }
    out.AddBe(quint32{ 1 });
    out.AddBe(static_cast<quint32>(this->groupBlocks));
    out.AddBe(static_cast<quint32>(this->groupCount));
    out.AddBe(quint32{ 0 });
    out.AddBe(static_cast<quint32>(this->logBlocks));
    out.AddBe(VERSION);
    out.AddBe(static_cast<quint16>(SECTOR_SIZE));
    out.AddBe(static_cast<quint16>(INODE_SIZE));
    out.AddBe(static_cast<quint16>(BLOCK_INODES));
    out.AddBytes(std::vector<quint8>(NAME_SIZE));
    for(const quint64 size : { BLOCK_SIZE, SECTOR_SIZE, INODE_SIZE, BLOCK_INODES })
    {
        out.AddU8(static_cast<quint8>(std::countr_zero(size)));
    }
    out.AddU8(static_cast<quint8>(this->groupShift));
    out.AddU8(0);
    out.AddU8(0);
    out.AddU8(MAX_INODE_PERCENT);
    out.AddBe(allInodes);
    out.AddBe(allInodes - this->inodeCount);
    out.AddBe(freeBlocks);
    out.AddBytes(std::vector<quint8>(3 * sizeof(quint64) + sizeof(quint32))); // real-time and quota
    out.AddBe(INODE_ALIGNMENT);
    out.AddBytes(std::vector<quint8>(3 * sizeof(quint32)));
    out.AddBe(quint32{ 1 }); // the unit of the log
    out.AddBe(FEATURES);
    out.AddBe(FEATURES);
    out.AddBe(quint64{ 0 });
    out.AddBe(HAS_KINDS);
    std::vector<quint8> sector = out.GetBytes();
    sector.resize(SECTOR_SIZE);
    SetSum(sector, SUM_PLACE);
    return sector;
}

std::vector<quint8> NXfsLayout::MakeSpaceState(quint64 group) const
{
    constexpr size_t ID_PLACE = 64;
    constexpr size_t SUM_PLACE = 216;
    const quint32 freeBlocks = static_cast<quint32>(GetFreeBlocks(group));
    NByteBuilder out;
    out.AddBytes(QByteArrayLiteral("XAGF"));
    out.AddBe(quint32{ 1 });
    out.AddBe(static_cast<quint32>(group));
    out.AddBe(static_cast<quint32>(this->groupBlocks));
    out.AddBe(POSITION_ROOT);
    out.AddBe(SIZE_ROOT);
    out.AddBe(quint32{ 0 });
    out.AddBe(quint32{ 1 }); // levels
    out.AddBe(quint32{ 1 });
    out.AddBe(quint32{ 0 });
    out.AddBe(quint32{ 1 }); // the first and the last spare block
    out.AddBe(SPARE_COUNT);
    out.AddBe(SPARE_COUNT);
    out.AddBe(freeBlocks);
    out.AddBe(freeBlocks); // the longest part
    out.AddBe(quint32{ 0 });
    Q_ASSERT(out.GetBytes().size() == ID_PLACE);
    out.AddBytes(this->id);
    std::vector<quint8> sector = out.GetBytes();
    sector.resize(SECTOR_SIZE);
    SetSum(sector, SUM_PLACE);
    return sector;
}

std::vector<quint8> NXfsLayout::MakeInodeState(quint64 group) const
{
    constexpr size_t LIST_COUNT = 64;
    constexpr size_t SUM_PLACE = 312;
    const quint64 chunks = CountChunks(group);
    const bool hasLast = chunks > 0 && group * this->groupChunks + chunks == DivideUp(this->inodeCount, CHUNK_INODES);
    quint32 levels = 1;
    for(quint64 blocks = DivideUp(chunks, LEAF_ITEMS); blocks > 1; blocks = DivideUp(blocks, NODE_ITEMS))
    {
        levels++;
    }
    NByteBuilder out;
    out.AddBytes(QByteArrayLiteral("XAGI"));
    out.AddBe(quint32{ 1 });
    out.AddBe(static_cast<quint32>(group));
    out.AddBe(static_cast<quint32>(this->groupBlocks));
    out.AddBe(static_cast<quint32>(chunks * CHUNK_INODES));
    out.AddBe(INODE_ROOT);
    out.AddBe(levels);
    out.AddBe(hasLast ? CountFreeInodes(group * this->groupChunks + chunks - 1) : 0);
    out.AddBe(chunks > 0 ? static_cast<quint32>((GetInodeStart(group) + (chunks - 1) * CHUNK_BLOCKS) * BLOCK_INODES) : EMPTY); // the newest ones
    out.AddBe(EMPTY);
    for(size_t index = 0; index < LIST_COUNT; index++)
    {
        out.AddBe(EMPTY); // deleted files that are still open
    }
    out.AddBytes(this->id);
    std::vector<quint8> sector = out.GetBytes();
    sector.resize(SECTOR_SIZE);
    SetSum(sector, SUM_PLACE);
    return sector;
}

std::vector<quint8> NXfsLayout::MakeSpareList(quint64 group) const
{
    constexpr size_t SUM_PLACE = 32;
    NByteBuilder out;
    out.AddBytes(QByteArrayLiteral("XAFL"));
    out.AddBe(static_cast<quint32>(group));
    out.AddBytes(this->id);
    out.AddBe(quint64{ 0 });
    out.AddBe(quint32{ 0 });
    out.AddBe(EMPTY);
    for(quint32 index = 0; index < SPARE_COUNT; index++)
    {
        out.AddBe(static_cast<quint32>(FIRST_SPARE) + index);
    }
    while(out.GetBytes().size() < SECTOR_SIZE)
    {
        out.AddBe(EMPTY);
    }
    std::vector<quint8> sector = out.GetBytes();
    SetSum(sector, SUM_PLACE);
    return sector;
}

NByteBuilder NXfsLayout::StartTreeBlock(quint64 group, quint64 place, const QByteArray& magic, quint32 level, quint32 count, std::pair<quint32, quint32> neighbors) const
{
    NByteBuilder out;
    out.AddBytes(magic);
    out.AddBe(static_cast<quint16>(level));
    out.AddBe(static_cast<quint16>(count));
    out.AddBe(neighbors.first);
    out.AddBe(neighbors.second);
    out.AddBe((group * this->groupBlocks + place) * BLOCK_SECTORS);
    out.AddBe(quint64{ 0 });
    out.AddBytes(this->id);
    out.AddBe(static_cast<quint32>(group));
    out.AddBe(quint32{ 0 }); // the sum
    return out;
}

// There is only one free part, so the trees have one item.
void NXfsLayout::WriteSpaceTree(quint64 group, const QByteArray& magic)
{
    constexpr size_t SUM_PLACE = TREE_HEADER - sizeof(quint32);
    const quint64 freeBlocks = GetFreeBlocks(group);
    NByteBuilder out = StartTreeBlock(group, this->layout.GetSize() / BLOCK_SIZE - group * this->groupBlocks, magic, 0, 1, { EMPTY, EMPTY });
    out.AddBe(static_cast<quint32>(this->groupBlocks - freeBlocks));
    out.AddBe(static_cast<quint32>(freeBlocks));
    std::vector<quint8> block = out.GetBytes();
    block.resize(BLOCK_SIZE);
    SetSum(block, SUM_PLACE);
    this->layout.AddData(block);
}

void NXfsLayout::MakeInodeTree(quint64 group)
{
    constexpr size_t SUM_PLACE = TREE_HEADER - sizeof(quint32);
    struct NItem
    {
        quint32 key = 0;
        quint32 place = 0; // or how many inodes are free
    };
    const quint64 chunks = CountChunks(group);
    std::vector<NItem> items;
    for(quint64 chunk = 0; chunk < chunks; chunk++)
    {
        items.push_back({ static_cast<quint32>((GetInodeStart(group) + chunk * CHUNK_BLOCKS) * BLOCK_INODES), CountFreeInodes(group * this->groupChunks + chunk) });
    }
    this->inodeTree.clear();
    quint32 place = static_cast<quint32>(GetInodeStart(group) + chunks * CHUNK_BLOCKS);
    quint32 level = 0;
    bool isRoot = false;
    while(!isRoot)
    {
        const size_t blocks = std::max<size_t>(DivideUp(items.size(), level == 0 ? LEAF_ITEMS : NODE_ITEMS), 1);
        isRoot = blocks == 1;
        const quint32 first = isRoot ? INODE_ROOT : place;
        std::vector<NItem> parents;
        for(size_t index = 0; index < blocks; index++)
        {
            const std::span<const NItem> part = std::span(items).subspan(items.size() * index / blocks, items.size() * (index + 1) / blocks - items.size() * index / blocks);
            const quint32 own = first + static_cast<quint32>(index);
            NByteBuilder out = StartTreeBlock(group, own, QByteArrayLiteral("IAB3"), level, static_cast<quint32>(part.size()), { index > 0 ? own - 1 : EMPTY, index + 1 < blocks ? own + 1 : EMPTY });
            for(const NItem& item : part)
            {
                out.AddBe(item.key);
                if(level == 0)
                {
                    constexpr quint64 ALL = std::numeric_limits<quint64>::max();
                    out.AddBe(item.place);
                    out.AddBe(item.place == 0 ? 0 : ALL << (CHUNK_INODES - item.place));
                }
            }
            std::vector<quint8> block = out.GetBytes();
            block.resize(BLOCK_SIZE);
            for(size_t item = 0; item < part.size() && level > 0; item++)
            {
                qToBigEndian(part[item].place, block.data() + TREE_HEADER + (NODE_ITEMS + item) * sizeof(quint32));
            }
            SetSum(block, SUM_PLACE);
            parents.push_back({ part.empty() ? 0 : part.front().key, own });
            this->inodeTree.insert(isRoot ? this->inodeTree.begin() : this->inodeTree.end(), std::move(block));
        }
        place += isRoot ? 0 : static_cast<quint32>(blocks);
        items = std::move(parents);
        level++;
    }
}

// An empty log: only a note that the volume was unmounted
void NXfsLayout::WriteLog()
{
    constexpr quint32 MAGIC = 0xFEEDBABE;
    constexpr quint32 VERSION = 2;
    constexpr quint64 FIRST_PLACE = 1ULL << 32;
    constexpr quint32 BUFFER_SIZE = 32768;
    constexpr quint32 OPERATION = 0xB0C0D0D0;
    constexpr size_t FORMAT_PLACE = 300;
    constexpr std::array<quint8, 8> NOTE{ 0xAA, 0x20, 0, 0, 0x6E, 0x55, 0, 0 };
    NByteBuilder out;
    out.AddBe(MAGIC);
    out.AddBe(quint32{ 1 }); // the first round
    out.AddBe(VERSION);
    out.AddBe(static_cast<quint32>(SECTOR_SIZE));
    out.AddBe(FIRST_PLACE);
    out.AddBe(FIRST_PLACE);
    out.AddBe(quint32{ 0 });
    out.AddBe(EMPTY);
    out.AddBe(quint32{ 1 }); // operations
    out.AddBe(OPERATION);    // each sector has the round here instead of its data
    out.AddBytes(std::vector<quint8>(FORMAT_PLACE - out.GetBytes().size()));
    out.AddBe(quint32{ 1 });
    out.AddBytes(this->id);
    out.AddBe(BUFFER_SIZE);
    out.Pad(SECTOR_SIZE);
    out.AddBe(quint32{ 1 });
    out.AddBe(static_cast<quint32>(NOTE.size()));
    out.AddBytes(NOTE);
    this->layout.AddData(out.GetBytes());
}

void NXfsLayout::WriteInodes(quint64 group)
{
    const quint64 first = group * this->groupChunks * CHUNK_INODES;
    for(quint64 index = first; index < first + CountChunks(group) * CHUNK_INODES; index++)
    {
        this->layout.AddData(MakeInode(index));
    }
}

std::vector<quint8> NXfsLayout::MakeInode(quint64 index) const
{
    constexpr quint8 VERSION = 3;
    constexpr quint8 FORMAT_INNER = 1;
    constexpr quint8 FORMAT_EXTENTS = 2;
    constexpr quint32 MODE_SPECIAL = 0100000;
    constexpr quint16 IS_BITMAP = 4; // of the real-time part
    constexpr size_t SUM_PLACE = 100;
    constexpr int TIME_COUNT = 3;
    const bool isUsed = index < this->inodeCount;
    const bool isSpecial = index > 0 && index < RESERVED_INODES;
    const NPackNode* const node = !isUsed || isSpecial ? nullptr : this->tree.GetNodes()[index == 0 ? 0 : index - RESERVED_INODES + 1].get();
    const NInode* const inode = node ? &this->inodes[node->index] : nullptr;
    const quint32 time = node ? static_cast<quint32>(std::clamp<qint64>(NUnixNode::GetTime(*node), std::numeric_limits<qint32>::min(), std::numeric_limits<qint32>::max())) : 0;
    quint64 blocks = 0;
    for(const NExtent& extent : inode ? inode->extents : std::vector<NExtent>())
    {
        blocks += extent.count;
    }
    NByteBuilder out;
    out.AddBytes(QByteArrayLiteral("IN"));
    out.AddBe(static_cast<quint16>(node ? NUnixNode::GetMode(*node) : isSpecial ? MODE_SPECIAL
                                                                                : 0));
    out.AddU8(VERSION);
    out.AddU8(!isUsed ? 0 : inode && !inode->inner.isEmpty() ? FORMAT_INNER
                                                             : FORMAT_EXTENTS);
    out.AddBe(quint16{ 0 });
    out.AddBe(quint64{ 0 }); // owner and group
    out.AddBe(node ? NUnixNode::GetLinkCount(*node) : isSpecial ? 1U
                                                                : 0U);
    out.AddBytes(std::vector<quint8>(3 * sizeof(quint32))); // project
    for(int field = 0; field < TIME_COUNT; field++)
    {
        out.AddBe(time);
        out.AddBe(quint32{ 0 });
    }
    out.AddBe(inode ? inode->size : 0);
    out.AddBe(blocks);
    out.AddBe(quint32{ 0 });
    out.AddBe(inode ? static_cast<quint32>(inode->extents.size()) : 0);
    out.AddBe(quint16{ 0 });
    out.AddU8(0); // no attributes
    out.AddU8(isUsed ? FORMAT_EXTENTS : 0);
    out.AddBytes(std::vector<quint8>(sizeof(quint32) + sizeof(quint16)));
    out.AddBe(index == 1 ? IS_BITMAP : quint16{ 0 });
    out.AddBe(quint32{ 0 }); // generation
    out.AddBe(EMPTY);
    out.AddLe(quint32{ 0 }); // the sum
    out.AddBe(quint64{ 1 });
    out.AddBytes(std::vector<quint8>(2 * sizeof(quint64) + 4 * sizeof(quint32)));
    out.AddBe(time); // when it was made
    out.AddBe(quint32{ 0 });
    out.AddBe(GetNumber(index));
    out.AddBytes(this->id);
    if(inode)
    {
        out.AddBytes(inode->inner);
        for(const NExtent& extent : inode->extents)
        {
            constexpr unsigned FIRST_SHIFT = 9;
            constexpr unsigned BLOCK_SHIFT = 21;
            constexpr unsigned HIGH_SHIFT = 43;
            const quint64 block = ToNumber(extent.block);
            out.AddBe((extent.first << FIRST_SHIFT) | (block >> HIGH_SHIFT));
            out.AddBe((block << BLOCK_SHIFT) | extent.count);
        }
    }
    std::vector<quint8> bytes = out.GetBytes();
    bytes.resize(INODE_SIZE);
    SetSum(bytes, SUM_PLACE);
    return bytes;
}

}
