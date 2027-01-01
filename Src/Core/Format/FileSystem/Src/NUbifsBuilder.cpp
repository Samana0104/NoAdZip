#include "NUbifsBuilder.h"

#include <QUuid>

#include "NArchiveError.h"
#include "NBlockCompressor.h"
#include "NChunkPacker.h"
#include "NDiskLayout.h"
#include "NFlashLayout.h"
#include "NUnixNode.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 MAGIC = 0x06101831;
constexpr size_t HEADER_SIZE = 24;
constexpr quint32 SUM_START = 0xFFFFFFFF;
constexpr size_t ALIGNMENT = 8;
constexpr quint8 EMPTY = 0xFF;

constexpr quint8 INODE_NODE = 0;
constexpr quint8 DATA_NODE = 1;
constexpr quint8 NAME_NODE = 2;
constexpr quint8 PAD_NODE = 5;
constexpr quint8 SUPER_NODE = 6;
constexpr quint8 MASTER_NODE = 7;
constexpr quint8 INDEX_NODE = 9;
constexpr quint8 START_NODE = 10;

constexpr unsigned TYPE_SHIFT = 29;
constexpr quint32 VALUE_MASK = (1U << TYPE_SHIFT) - 1;
constexpr quint8 INODE_KEY = 0;
constexpr quint8 DATA_KEY = 1;
constexpr quint8 NAME_KEY = 2;

constexpr quint32 ROOT = 1;
constexpr quint64 FIRST_NODE = 1;
constexpr quint32 FIRST_NUMBER = 64; // of the other files
constexpr size_t PIECE_SIZE = 4096;
constexpr size_t DATA_HEADER = 48;
constexpr size_t NAME_HEADER = 56;
constexpr size_t INODE_SIZE = 160;
constexpr size_t INDEX_HEADER = 28;
constexpr size_t BRANCH_SIZE = 20;
constexpr quint32 FANOUT = 8; // of the index
constexpr quint32 SUPER_BLOCKS = 1;
constexpr quint32 MASTER_BLOCKS = 2;
constexpr quint32 ORPHAN_BLOCKS = 1;
constexpr quint32 HEAD_BLOCKS = SUPER_BLOCKS + MASTER_BLOCKS;

struct NMethod
{
    QLatin1String name;
    NBlockMethod method;
    quint16 number; // in the image
};

constexpr std::array METHODS{
    NMethod{ QLatin1String("lzo"), NBlockMethod::LZO, 1 },
    NMethod{ QLatin1String("zlib"), NBlockMethod::DEFLATE, 2 },
    NMethod{ QLatin1String("zstd"), NBlockMethod::ZSTD, 3 },
    NMethod{ QLatin1String("none"), NBlockMethod::STORED, 0 },
};

[[nodiscard]] constexpr quint64 AlignUp(quint64 value, quint64 unit)
{
    return (value + unit - 1) / unit * unit;
}

[[nodiscard]] constexpr quint64 MakeKey(quint64 inode, quint8 type, quint32 value)
{
    return (inode << 32) | (quint64{ type } << TYPE_SHIFT) | value;
}

[[nodiscard]] quint32 GetNumber(const NPackNode& node)
{
    return node.parent ? FIRST_NUMBER + static_cast<quint32>(node.index) : ROOT;
}

// The hash "r5" of ReiserFS
[[nodiscard]] quint32 GetNameHash(const QByteArray& name)
{
    constexpr quint32 FACTOR = 11;
    constexpr quint32 RESERVED = 2;
    quint32 hash = 0;
    for(const char letter : name)
    {
        const int value = static_cast<signed char>(letter);
        hash += static_cast<quint32>(value << 4);
        hash += static_cast<quint32>(value >> 4);
        hash *= FACTOR;
    }
    hash &= VALUE_MASK;
    return hash <= RESERVED ? hash + RESERVED + 1 : hash;
}

[[nodiscard]] size_t GetNameSize(const QByteArray& name)
{
    return NAME_HEADER + static_cast<size_t>(name.size()) + 1;
}

void AddKey(NByteBuilder& node, quint64 key)
{
    node.AddLe(static_cast<quint32>(key >> 32));
    node.AddLe(static_cast<quint32>(key));
}

// In the nodes themselves, a key has room for 16 bytes.
void AddLongKey(NByteBuilder& node, quint64 key)
{
    AddKey(node, key);
    node.AddLe(quint64{ 0 });
}

}

NUbifsBuilder::NUbifsBuilder(const NPackJob& job, const NPackInput& input, const NGeometry& newGeometry, NWriteBlock newWriteBlock)
    : input(input)
    , geometry(newGeometry)
    , writeBlock(std::move(newWriteBlock))
    , tree(job.items)
    , level(job.level)
{
    const auto found = std::ranges::find(METHODS, job.values.value(QStringLiteral("method")), &NMethod::name);
    const NMethod& chosen = found != METHODS.end() ? *found : METHODS.front();
    this->method = chosen.method;
    this->methodNumber = chosen.number;
}

QStringList NUbifsBuilder::GetMethods()
{
    QStringList names;
    for(const NMethod& item : METHODS)
    {
        names.push_back(item.name);
    }
    return names;
}

// The tables at the start depend on how large the volume can get, so this has to be known before the files are packed.
void NUbifsBuilder::SetGeometry()
{
    constexpr quint32 DEFAULT_MAX_BLOCKS = 4096;
    constexpr quint64 MAX_JOURNAL = 8ULL * 1024 * 1024;
    constexpr quint64 JOURNAL_SHARE = 8;
    constexpr quint64 MIN_JOURNAL_BLOCKS = 4;
    constexpr quint64 REFERENCE_SIZE = 64;
    constexpr quint32 MIN_LOG_BLOCKS = 2;
    constexpr quint32 MIN_TREE_BLOCKS = 2;
    constexpr quint64 WASTED = DATA_HEADER + PIECE_SIZE;
    constexpr quint64 SPARE_BLOCKS = 32;
    const quint64 blockSize = this->geometry.blockSize;
    if(this->geometry.maxBlocks == 0)
    {
        quint64 size = 0;
        for(const std::unique_ptr<NPackNode>& node : this->tree.GetNodes())
        {
            constexpr quint64 OTHER_NODES = INODE_SIZE + NAME_HEADER + 256 + 4 * BRANCH_SIZE;
            const quint64 fileSize = node->item ? node->item->size : 0;
            size += fileSize + (fileSize / PIECE_SIZE + 1) * (DATA_HEADER + ALIGNMENT + 2 * BRANCH_SIZE) + OTHER_NODES;
        }
        const quint64 needed = size / (blockSize - std::min(WASTED, blockSize / 2)) + SPARE_BLOCKS;
        this->geometry.maxBlocks = static_cast<quint32>(std::clamp<quint64>(needed * 2, DEFAULT_MAX_BLOCKS, std::numeric_limits<qint32>::max()));
    }
    const quint64 usable = this->geometry.maxBlocks - HEAD_BLOCKS - ORPHAN_BLOCKS - MIN_LOG_BLOCKS - MIN_TREE_BLOCKS;
    this->journalSize = std::clamp(usable / JOURNAL_SHARE * blockSize, MIN_JOURNAL_BLOCKS * blockSize, std::max(MAX_JOURNAL, MIN_JOURNAL_BLOCKS * blockSize));
    const quint64 journalBlocks = (this->journalSize + blockSize - 1) / blockSize;
    const quint64 logSize = journalBlocks * AlignUp(REFERENCE_SIZE, this->geometry.pageSize);
    this->logBlocks = std::max(static_cast<quint32>((logSize + blockSize - 1) / blockSize) * 2 + 1, MIN_LOG_BLOCKS);

    NFlashTree::NGeometry space;
    space.blockSize = this->geometry.blockSize;
    space.pageSize = this->geometry.pageSize;
    space.firstBlock = HEAD_BLOCKS + this->logBlocks;
    space.maxBlocks = this->geometry.maxBlocks;
    space.dataBlocks = this->geometry.maxBlocks - space.firstBlock - ORPHAN_BLOCKS - MIN_TREE_BLOCKS;
    space.maxDataBlocks = space.dataBlocks;
    this->spaceTree.emplace(space);
    this->dataStart = space.firstBlock + this->spaceTree->GetBlockCount() + ORPHAN_BLOCKS;
    // Without the blocks that the tree itself takes
    space.dataBlocks = this->geometry.maxBlocks - this->dataStart;
    space.maxDataBlocks = space.dataBlocks;
    const quint32 treeBlocks = this->spaceTree->GetBlockCount();
    this->spaceTree.emplace(space);
    this->dataStart = space.firstBlock + std::max(treeBlocks, this->spaceTree->GetBlockCount()) + ORPHAN_BLOCKS;
}

quint32 NUbifsBuilder::Write()
{
    constexpr quint32 WRITE_BLOCKS = 7; // that are needed to change files
    constexpr quint32 MIN_DATA_BLOCKS = 6;
    SetGeometry();
    this->number = FIRST_NODE;
    const std::vector<quint8> empty(this->geometry.blockSize, EMPTY);
    for(quint32 index = 0; index < this->dataStart; index++)
    {
        this->writeBlock(index, empty);
    }
    NOrderedPool pool(std::max(1U, std::thread::hardware_concurrency()));
    for(const std::unique_ptr<NPackNode>& node : this->tree.GetNodes())
    {
        if(node->IsDirectory())
        {
            pool.AddStep([this, folder = node.get()]
                         {
                             AddNames(*folder);
                         });
        }
        else
        {
            AddFile(*node, pool);
        }
    }
    pool.Finish();
    EndBlock();
    AddIndex();
    // One empty block is for cleaning up. A volume has to have a few more.
    do
    {
        this->writeBlock(this->dataStart + static_cast<quint32>(this->spaces.size()), empty);
        this->spaces.push_back({ this->geometry.blockSize, 0, false });
    } while(this->spaces.size() < WRITE_BLOCKS + MIN_DATA_BLOCKS);
    const quint32 blockCount = this->dataStart + static_cast<quint32>(this->spaces.size());
    if(blockCount > this->geometry.maxBlocks)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    AddHeadBlocks();
    return blockCount;
}

void NUbifsBuilder::AddNames(const NPackNode& folder)
{
    constexpr size_t TYPE_PLACE = 49;
    constexpr quint8 KIND_FILE = 0;
    constexpr quint8 KIND_FOLDER = 1;
    constexpr quint8 KIND_LINK = 2;
    quint64 size = INODE_SIZE;
    for(const NPackNode* child : folder.children)
    {
        const QByteArray name = NUnixNode::GetName(*child);
        size += AlignUp(GetNameSize(name), ALIGNMENT);
        const quint64 key = MakeKey(GetNumber(folder), NAME_KEY, GetNameHash(name));
        NByteBuilder node = StartNode(NAME_NODE);
        AddLongKey(node, key);
        node.AddLe(quint64{ GetNumber(*child) });
        node.AddBytes(QByteArray(static_cast<qsizetype>(TYPE_PLACE - node.GetBytes().size()), '\0'));
        node.AddU8(child->IsDirectory() ? KIND_FOLDER : child->item->IsLink() ? KIND_LINK
                                                                              : KIND_FILE);
        node.AddLe(static_cast<quint16>(name.size()));
        node.AddLe(quint32{ 0 });
        node.AddBytes(name);
        node.AddU8(0);
        this->items.push_back(AddNode(std::move(node), key));
    }
    AddInode(folder, size, {});
}

void NUbifsBuilder::AddFile(const NPackNode& node, NOrderedPool& pool)
{
    const NPackItem& item = *node.item;
    if(item.IsLink())
    {
        const QByteArray target = item.linkTarget.toUtf8();
        if(static_cast<size_t>(target.size()) > PIECE_SIZE)
        {
            ThrowUnsupported(item.path);
        }
        pool.AddStep([this, &node, target]
                     {
                         AddInode(node, static_cast<quint64>(target.size()), target);
                     });
        return;
    }
    if(item.size / PIECE_SIZE > VALUE_MASK)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    const NChunkPacker::NPack pack = [this](std::span<const quint8> data)
    {
        constexpr size_t MIN_SIZE = 128;
        constexpr size_t MIN_GAIN = 64;
        std::vector<quint8> packed = data.size() >= MIN_SIZE ? NBlockCompressor::Pack(this->method, data, this->level) : std::vector<quint8>();
        if(packed.size() + MIN_GAIN > data.size())
        {
            packed.clear();
        }
        return packed;
    };
    const auto position = std::make_shared<quint32>(0);
    const NSourcePtr source = this->input.Open(item);
    NChunkPacker::Add(*source, PIECE_SIZE, &this->input.GetMonitor(), pack, [this, position, inode = GetNumber(node)](std::span<const quint8> data, const std::vector<quint8>& packed)
                      {
                          const quint64 key = MakeKey(inode, DATA_KEY, (*position)++);
                          const bool isHole = std::ranges::all_of(data, [](quint8 value)
                                                                  {
                                                                      return value == 0;
                                                                  });
                          if(isHole)
                          {
                              return;
                          }
                          NByteBuilder piece = StartNode(DATA_NODE);
                          AddLongKey(piece, key);
                          piece.AddLe(static_cast<quint32>(data.size()));
                          piece.AddLe(packed.empty() ? quint16{ 0 } : this->methodNumber);
                          piece.AddLe(quint16{ 0 });
                          piece.AddBytes(packed.empty() ? data : std::span<const quint8>(packed));
                          this->items.push_back(AddNode(std::move(piece), key));
                      },
                      pool);
    pool.AddStep([this, &node]
                 {
                     AddInode(node, node.item->size, {});
                 });
}

void NUbifsBuilder::AddInode(const NPackNode& node, quint64 size, const QByteArray& data)
{
    constexpr quint32 CAN_PACK = 1;
    const quint64 key = MakeKey(GetNumber(node), INODE_KEY, 0);
    const quint64 time = static_cast<quint64>(NUnixNode::GetTime(node));
    NByteBuilder out = StartNode(INODE_NODE);
    AddLongKey(out, key);
    out.AddLe(FIRST_NODE); // when it was made. All data has to come later.
    out.AddLe(size);
    for(int index = 0; index < 3; index++)
    {
        out.AddLe(time);
    }
    out.AddBytes(QByteArray(3 * sizeof(quint32), '\0')); // parts of seconds
    out.AddLe(NUnixNode::GetLinkCount(node));
    out.AddLe(quint64{ 0 }); // owner and group
    out.AddLe(NUnixNode::GetMode(node));
    out.AddLe(CAN_PACK);
    out.AddLe(static_cast<quint32>(data.size()));
    out.AddBytes(QByteArray(16, '\0')); // attributes
    out.AddLe(this->methodNumber);
    out.Pad(INODE_SIZE);
    out.AddBytes(data);
    this->items.push_back(AddNode(std::move(out), key));
}

// The lowest level has the places of all nodes, sorted by their keys.
void NUbifsBuilder::AddIndex()
{
    this->isIndex = true;
    std::ranges::stable_sort(this->items, {}, &NItem::key);
    std::vector<NItem> children = std::move(this->items);
    quint16 level = 0;
    do
    {
        std::vector<NItem> parents;
        for(size_t start = 0; start < children.size(); start += FANOUT)
        {
            const size_t count = std::min<size_t>(FANOUT, children.size() - start);
            NByteBuilder node = StartNode(INDEX_NODE);
            node.AddLe(static_cast<quint16>(count));
            node.AddLe(level);
            for(size_t index = start; index < start + count; index++)
            {
                const NItem& child = children[index];
                node.AddLe(child.place.block);
                node.AddLe(child.place.offset);
                node.AddLe(child.size);
                AddKey(node, child.key);
            }
            this->indexSize += AlignUp(node.GetBytes().size(), ALIGNMENT);
            parents.push_back(AddNode(std::move(node), children[start].key));
        }
        children = std::move(parents);
        level++;
    } while(children.size() > 1);
    this->root = children.front();
    this->indexEnd = { this->root.place.block, static_cast<quint32>(AlignUp(this->block.size(), this->geometry.pageSize)) };
    EndBlock();
}

NByteBuilder NUbifsBuilder::StartNode(quint8 type)
{
    NByteBuilder node;
    node.AddLe(MAGIC);
    node.AddLe(quint32{ 0 }); // the sum and the size come later
    node.AddLe(++this->number);
    node.AddLe(quint32{ 0 });
    node.AddU8(type);
    node.Pad(HEADER_SIZE);
    return node;
}

void NUbifsBuilder::FinishNode(NByteBuilder& node) const
{
    constexpr size_t SUM_PLACE = 4;
    constexpr size_t SUM_FIRST = 8;
    constexpr size_t SIZE_PLACE = 16;
    std::array<quint8, sizeof(quint32)> bytes;
    qToLittleEndian(static_cast<quint32>(node.GetBytes().size()), bytes.data());
    node.SetBytes(SIZE_PLACE, bytes);
    qToLittleEndian(NFlashLayout::GetSum(std::span(node.GetBytes()).subspan(SUM_FIRST), SUM_START), bytes.data());
    node.SetBytes(SUM_PLACE, bytes);
}

NUbifsBuilder::NItem NUbifsBuilder::AddNode(NByteBuilder node, quint64 key)
{
    constexpr size_t MAX_ITEMS = 1'000'000'000;
    FinishNode(node);
    const std::vector<quint8>& bytes = node.GetBytes();
    if(this->items.size() > MAX_ITEMS)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    if(this->block.size() + bytes.size() > this->geometry.blockSize)
    {
        EndBlock();
    }
    NItem item;
    item.key = key;
    item.place = { this->dataStart + static_cast<quint32>(this->spaces.size()), static_cast<quint32>(this->block.size()) };
    item.size = static_cast<quint32>(bytes.size());
    this->block.insert(this->block.end(), bytes.begin(), bytes.end());
    this->block.resize(std::min<size_t>(AlignUp(this->block.size(), ALIGNMENT), this->geometry.blockSize));
    return item;
}

void NUbifsBuilder::EndBlock()
{
    if(this->block.empty())
    {
        return;
    }
    constexpr size_t PAD_SIZE = 28;
    constexpr quint8 PAD_BYTE = 0xCE;
    const size_t used = this->block.size();
    const size_t written = AlignUp(used, this->geometry.pageSize);
    if(written - used >= PAD_SIZE)
    {
        NByteBuilder pad = StartNode(PAD_NODE);
        pad.AddLe(static_cast<quint32>(written - used - PAD_SIZE));
        FinishNode(pad);
        // Its size does not count the bytes that follow.
        this->block.insert(this->block.end(), pad.GetBytes().begin(), pad.GetBytes().end());
        this->block.resize(written);
    }
    this->block.resize(written, PAD_BYTE);
    this->spaces.push_back({ this->geometry.blockSize - static_cast<quint32>(written), static_cast<quint32>(written - used), this->isIndex });
    this->block.resize(this->geometry.blockSize, EMPTY);
    this->writeBlock(this->dataStart + static_cast<quint32>(this->spaces.size()) - 1, this->block);
    this->block.clear();
}

void NUbifsBuilder::WriteHeadBlock(quint32 block, const std::vector<quint8>& data) const
{
    std::vector<quint8> bytes = data;
    bytes.resize(this->geometry.blockSize, EMPTY);
    this->writeBlock(block, bytes);
}

// How much of the space in a block may be too small for a large node
quint32 NUbifsBuilder::GetDark(quint32 space) const
{
    constexpr quint32 MAX_NODE = 4256;
    constexpr quint32 MIN_NODE = 56;
    const quint32 limit = static_cast<quint32>(AlignUp(MAX_NODE, this->geometry.pageSize));
    return space < limit ? space : space - limit < MIN_NODE ? space - MIN_NODE
                                                            : limit;
}

void NUbifsBuilder::AddHeadBlocks()
{
    constexpr quint32 MIN_NODE = 56;
    constexpr size_t SUPER_SIZE = 4096;
    constexpr size_t MASTER_SIZE = 512;
    constexpr quint32 IS_LARGE = 2;
    constexpr quint32 HAS_ERASED_PAGES = 4; // tools leave them out, so the system has to write them once more
    constexpr quint32 VERSION = 4;
    constexpr quint32 HEAD_COUNT = 1;
    constexpr quint32 TIME_STEP = 1'000'000'000;
    constexpr quint32 HAS_NO_ORPHANS = 2;
    const quint32 dataBlocks = static_cast<quint32>(this->spaces.size());
    const quint32 blockCount = this->dataStart + dataBlocks;
    const quint32 treeStart = HEAD_BLOCKS + this->logBlocks;
    const quint32 treeBlocks = this->dataStart - ORPHAN_BLOCKS - treeStart;
    const quint32 cleanBlock = blockCount - 1;
    NFlashTree& spaceBlocks = *this->spaceTree;
    spaceBlocks.Build(this->spaces, this->dataStart, treeBlocks);
    for(quint32 index = 0; index < treeBlocks; index++)
    {
        this->writeBlock(treeStart + index, std::span(spaceBlocks.GetBytes()).subspan(size_t{ index } * this->geometry.blockSize, this->geometry.blockSize));
    }

    NByteBuilder super = StartNode(SUPER_NODE);
    super.AddLe(quint32{ 0 }); // the kinds of hash and key
    super.AddLe((spaceBlocks.IsLarge() ? IS_LARGE : 0) | HAS_ERASED_PAGES);
    super.AddLe(this->geometry.pageSize);
    super.AddLe(this->geometry.blockSize);
    super.AddLe(blockCount);
    super.AddLe(this->geometry.maxBlocks);
    super.AddLe(std::min(this->journalSize, quint64{ dataBlocks } * this->geometry.blockSize));
    super.AddLe(this->logBlocks);
    super.AddLe(treeBlocks);
    super.AddLe(ORPHAN_BLOCKS);
    super.AddLe(HEAD_COUNT);
    super.AddLe(FANOUT);
    super.AddLe(NFlashTree::SAVED_COUNT);
    super.AddLe(VERSION);
    super.AddLe(this->methodNumber);
    super.AddLe(quint16{ 0 });
    super.AddBytes(QByteArray(16, '\0')); // space that only the administrator may use
    super.AddLe(TIME_STEP);
    super.AddBytes(QUuid::createUuid().toRfc4122());
    super.Pad(SUPER_SIZE);
    FinishNode(super);
    WriteHeadBlock(0, super.GetBytes());

    NByteBuilder start = StartNode(START_NODE);
    start.AddLe(quint64{ 0 });
    FinishNode(start);
    start.Pad(this->geometry.pageSize);
    std::vector<quint8> startBytes = start.GetBytes();
    std::fill(startBytes.begin() + 32, startBytes.end(), EMPTY);
    WriteHeadBlock(HEAD_BLOCKS, startBytes);

    quint64 free = 0;
    quint64 dirty = 0;
    quint64 used = 0;
    quint64 dead = 0;
    quint64 dark = 0;
    quint32 emptyBlocks = 0;
    quint32 indexBlocks = 0;
    for(const NFlashTree::NSpace& space : this->spaces)
    {
        const quint32 left = space.free + space.dirty;
        free += space.free;
        dirty += space.dirty;
        emptyBlocks += space.free == this->geometry.blockSize ? 1 : 0;
        indexBlocks += space.isIndex ? 1 : 0;
        if(!space.isIndex)
        {
            used += this->geometry.blockSize - left;
            const bool isDead = left < AlignUp(MIN_NODE, this->geometry.pageSize);
            dead += isDead ? left : 0;
            dark += isDead ? 0 : GetDark(left);
        }
    }
    for(quint32 copy = 0; copy < MASTER_BLOCKS; copy++)
    {
        NByteBuilder master = StartNode(MASTER_NODE);
        master.AddLe(quint64{ GetNumber(*this->tree.GetNodes().back()) } + FIRST_NUMBER);
        master.AddLe(quint64{ 0 }); // how often it was written
        master.AddLe(HAS_NO_ORPHANS);
        master.AddLe(HEAD_BLOCKS); // the log
        master.AddLe(this->root.place.block);
        master.AddLe(this->root.place.offset);
        master.AddLe(this->root.size);
        master.AddLe(cleanBlock);
        master.AddLe(this->indexEnd.block);
        master.AddLe(this->indexEnd.offset);
        master.AddLe(this->indexSize);
        master.AddLe(free);
        master.AddLe(dirty);
        master.AddLe(used);
        master.AddLe(dead);
        master.AddLe(dark);
        for(const NFlashTree::NPlace& place : { spaceBlocks.GetRoot(), spaceBlocks.GetEnd(), spaceBlocks.GetTable(), spaceBlocks.GetSaved() })
        {
            master.AddLe(place.block);
            master.AddLe(place.offset);
        }
        master.AddLe(this->dataStart);
        master.AddLe(emptyBlocks);
        master.AddLe(indexBlocks);
        master.AddLe(blockCount);
        master.Pad(MASTER_SIZE);
        FinishNode(master);
        std::vector<quint8> bytes = master.GetBytes();
        const size_t written = AlignUp(bytes.size(), this->geometry.pageSize);
        if(written > bytes.size())
        {
            NByteBuilder pad = StartNode(PAD_NODE);
            pad.AddLe(static_cast<quint32>(written - bytes.size() - INDEX_HEADER));
            FinishNode(pad);
            bytes.insert(bytes.end(), pad.GetBytes().begin(), pad.GetBytes().end());
            bytes.resize(written);
        }
        WriteHeadBlock(SUPER_BLOCKS + copy, bytes);
    }
}

void NUbifsBuilder::WriteImage(const NPackJob& job, const NPackInput& input, NFileWriter& out)
{
    const NFlashLayout::NFlash flash = NFlashLayout::ReadFlash(job);
    NGeometry geometry;
    geometry.blockSize = flash.eraseSize - flash.dataStart;
    geometry.pageSize = flash.pageSize;
    geometry.maxBlocks = static_cast<quint32>(NDiskLayout::ReadSize(job.values.value(NDiskLayout::SIZE_SLOT)) / flash.eraseSize);
    NUbifsBuilder builder(job, input, geometry, [&out, size = quint64{ geometry.blockSize }](quint32 block, std::span<const quint8> data)
                          {
                              if(block * size < out.GetPos())
                              {
                                  out.WriteAt(block * size, data);
                              }
                              else
                              {
                                  out.Write(data);
                              }
                          });
    [[maybe_unused]] const quint32 blockCount = builder.Write();
}

}
