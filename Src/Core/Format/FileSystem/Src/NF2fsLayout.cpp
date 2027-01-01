#include "NF2fsLayout.h"

#include <QUuid>

#include "NArchiveError.h"
#include "NCrc32.h"
#include "NUnixNode.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 MAGIC = 0xF2F52010;
constexpr quint32 SEGMENT_BLOCKS = 512;
constexpr quint32 FIRST_BLOCK = SEGMENT_BLOCKS; // behind the superblocks
constexpr quint32 CHECKPOINT_SEGMENTS = 2;
constexpr quint32 ROOT = 3;
constexpr quint32 HOLE = 0xFFFFFFFF;
constexpr quint64 FOOTER_SIZE = 24;
constexpr quint32 NODE_ITEMS = 1018;     // numbers in a node
constexpr quint32 INODE_ITEMS = 923;     // and in an inode
constexpr quint32 TABLE_ITEMS = 455;     // nodes in a block of the table
constexpr quint32 USAGE_ITEMS = 55;      // segments in a block of the table
constexpr quint64 MAX_INNER_SIZE = 3688; // of files that are in their inode

constexpr quint32 BUCKET_BLOCKS = 2;
constexpr quint32 FOLDER_ITEMS = 214; // in a block
constexpr quint32 ITEM_START = 30;
constexpr quint32 ITEM_SIZE = 11;
constexpr quint32 NAME_SIZE = 8;

[[nodiscard]] constexpr quint32 DivideUp(quint64 value, quint64 unit)
{
    return static_cast<quint32>((value + unit - 1) / unit);
}

// By the place of its hash, a name is found without reading the whole folder. This one is made with TEA.
[[nodiscard]] quint32 GetHash(const QByteArray& name)
{
    constexpr quint32 DELTA = 0x9E3779B9;
    constexpr int ROUNDS = 16;
    constexpr qsizetype PIECE_SIZE = 16;
    quint32 first = 0x67452301;
    quint32 second = 0xEFCDAB89;
    for(qsizetype start = 0; start < name.size(); start += PIECE_SIZE)
    {
        const quint32 left = static_cast<quint32>(name.size() - start);
        const quint32 filler = (left | (left << 8)) * 0x10001;
        std::array<quint32, PIECE_SIZE / sizeof(quint32)> key{};
        for(size_t word = 0; word < key.size(); word++)
        {
            key[word] = filler;
            for(size_t index = word * sizeof(quint32); index < (word + 1) * sizeof(quint32) && index < left; index++)
            {
                key[word] = static_cast<quint8>(name.at(start + static_cast<qsizetype>(index))) + (key[word] << 8);
            }
        }
        quint32 sum = 0;
        quint32 one = first;
        quint32 two = second;
        for(int round = 0; round < ROUNDS; round++)
        {
            sum += DELTA;
            one += ((two << 4) + key[0]) ^ (two + sum) ^ ((two >> 5) + key[1]);
            two += ((one << 4) + key[2]) ^ (one + sum) ^ ((one >> 5) + key[3]);
        }
        first += one;
        second += two;
    }
    return first;
}

}

NF2fsLayout::NF2fsLayout(const QList<NPackItem>& items, quint64 size)
    : tree(items)
    , files(tree.GetNodes().size())
    , places(ROOT + tree.GetNodes().size())
{
    for(const std::unique_ptr<NPackNode>& node : this->tree.GetNodes())
    {
        node->IsDirectory() ? AddFolder(*node) : AddFile(*node);
    }
    // The nodes have the places of the data, which depend on how many nodes there are. So the first time is only for counting.
    AddNodes();
    SetGeometry(size);
    AddNodes();

    AddSuper();
    AddCheckpoint(1);
    AddCheckpoint(0);
    AddUsage();
    AddNodeTable();
    AddSummaries();
    for(const NStream& stream : this->streams)
    {
        this->layout.AddLayout(stream.content);
        this->layout.Align(quint64{ SEGMENT_BLOCKS } * BLOCK_SIZE);
        this->layout.AddZeros((this->mainStart + (stream.firstSegment + CountSegments(stream)) * quint64{ SEGMENT_BLOCKS }) * BLOCK_SIZE - this->layout.GetSize());
    }
    this->layout.AddZeros(quint64{ this->mainSegments - this->usedSegments } * SEGMENT_BLOCKS * BLOCK_SIZE);
}

const NPackLayout& NF2fsLayout::GetLayout() const
{
    return this->layout;
}

quint32 NF2fsLayout::GetNumber(const NPackNode& node)
{
    return ROOT + static_cast<quint32>(node.index);
}

bool NF2fsLayout::IsInner(const NPackNode& node)
{
    const quint64 size = NUnixNode::GetDataSize(node);
    return size > 0 && size <= MAX_INNER_SIZE;
}

// There is always a block left in the last segment, because the next one is written there.
quint32 NF2fsLayout::CountSegments(const NStream& stream)
{
    return static_cast<quint32>(stream.owners.size() / SEGMENT_BLOCKS) + 1;
}

// A folder is a list of hash tables, each twice as large as the one before. A name can be in any of them.
void NF2fsLayout::AddFolder(const NPackNode& node)
{
    constexpr quint8 KIND_FILE = 1;
    constexpr quint8 KIND_FOLDER = 2;
    constexpr quint8 KIND_LINK = 7;
    constexpr int MAX_DEPTH = 24;
    struct NBlock
    {
        std::vector<quint8> bytes = std::vector<quint8>(BLOCK_SIZE);
        quint32 used = 0;
    };
    std::map<quint32, NBlock> blocks;
    NData& data = this->files[node.index];
    data.stream = HOT_DATA;
    const auto add = [&](const QByteArray& name, quint32 hash, const NPackNode& target)
    {
        const quint32 needed = DivideUp(static_cast<quint64>(name.size()), NAME_SIZE);
        quint32 tableStart = 0;
        for(int level = 0; level < MAX_DEPTH; level++)
        {
            const quint32 buckets = quint32{ 1 } << level;
            const quint32 bucketStart = tableStart + hash % buckets * BUCKET_BLOCKS;
            tableStart += buckets * BUCKET_BLOCKS;
            for(quint32 number = bucketStart; number < bucketStart + BUCKET_BLOCKS; number++)
            {
                const auto found = blocks.find(number);
                if(found != blocks.end() && found->second.used + needed > FOLDER_ITEMS)
                {
                    continue;
                }
                NBlock& block = blocks[number];
                NByteBuilder item;
                item.AddLe(hash);
                item.AddLe(GetNumber(target));
                item.AddLe(static_cast<quint16>(name.size()));
                item.AddU8(target.IsDirectory() ? KIND_FOLDER : target.item->IsLink() ? KIND_LINK
                                                                                      : KIND_FILE);
                std::ranges::copy(item.GetBytes(), block.bytes.begin() + ITEM_START + block.used * ITEM_SIZE);
                std::ranges::copy(name, block.bytes.begin() + ITEM_START + FOLDER_ITEMS * ITEM_SIZE + block.used * NAME_SIZE);
                for(quint32 index = block.used; index < block.used + needed; index++)
                {
                    block.bytes[index / 8] |= static_cast<quint8>(1 << index % 8);
                }
                block.used += needed;
                data.depth = std::max(data.depth, static_cast<quint32>(level) + 1);
                return;
            }
        }
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    };
    add(QByteArrayLiteral("."), 0, node);
    add(QByteArrayLiteral(".."), 0, node.parent ? *node.parent : node);
    for(const NPackNode* child : node.children)
    {
        const QByteArray name = NUnixNode::GetName(*child);
        add(name, GetHash(name), *child);
    }

    NStream& stream = this->streams[HOT_DATA];
    data.count = blocks.rbegin()->first + 1;
    data.blocks.resize(data.count, HOLE);
    for(const auto& [number, block] : blocks)
    {
        data.blocks[number] = static_cast<quint32>(stream.owners.size());
        stream.owners.emplace_back();
        stream.content.AddData(block.bytes);
    }
}

void NF2fsLayout::AddFile(const NPackNode& node)
{
    const quint64 size = NUnixNode::GetDataSize(node);
    NStream& stream = this->streams[WARM_DATA];
    if(size == 0 || IsInner(node))
    {
        return;
    }
    constexpr quint64 MAX_BLOCKS = 1ULL << 31;
    NData& data = this->files[node.index];
    if(size / BLOCK_SIZE + stream.owners.size() >= MAX_BLOCKS)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    data.first = static_cast<quint32>(stream.owners.size());
    data.count = DivideUp(size, BLOCK_SIZE);
    stream.owners.resize(stream.owners.size() + data.count);
    if(node.item->IsLink())
    {
        stream.content.AddData(node.item->linkTarget.toUtf8());
    }
    else
    {
        stream.content.AddFile(*node.item);
    }
    stream.content.Align(BLOCK_SIZE);
}

void NF2fsLayout::AddNodes()
{
    this->places.assign(ROOT + this->files.size(), {});
    for(const NStreamKind kind : { HOT_NODE, WARM_NODE, COLD_NODE })
    {
        this->streams[kind] = {};
    }
    for(const std::unique_ptr<NPackNode>& node : this->tree.GetNodes())
    {
        AddInode(*node);
    }
    this->usedSegments = 0;
    for(NStream& stream : this->streams)
    {
        stream.firstSegment = this->usedSegments;
        this->usedSegments += CountSegments(stream);
    }
}

void NF2fsLayout::AddInode(const NPackNode& node)
{
    constexpr quint8 HAS_INNER_DATA = 0x2 | 0x8;
    constexpr size_t NAME_PLACE = 92;
    constexpr size_t ADDRESS_PLACE = 360;
    constexpr std::array<int, 5> LEVELS{ 0, 0, 1, 1, 2 };
    const NData& data = this->files[node.index];
    const quint32 number = GetNumber(node);
    const quint64 time = static_cast<quint64>(NUnixNode::GetTime(node));
    const bool isInner = IsInner(node);

    NByteBuilder addresses;
    NTreeState state{ data, number };
    AddAddresses(addresses, state, number, INODE_ITEMS);
    for(const int level : LEVELS)
    {
        addresses.AddLe(state.next < data.count ? AddNode(state, level) : 0);
    }
    if(state.next < data.count)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    const quint32 holes = static_cast<quint32>(std::ranges::count(data.blocks, HOLE));
    const QByteArray name = NUnixNode::GetName(node);
    NByteBuilder out;
    out.AddLe(static_cast<quint16>(NUnixNode::GetMode(node)));
    out.AddU8(0);
    out.AddU8(isInner ? HAS_INNER_DATA : 0);
    out.AddLe(quint64{ 0 }); // owner and group
    out.AddLe(NUnixNode::GetLinkCount(node));
    out.AddLe(node.IsDirectory() ? quint64{ data.count } * BLOCK_SIZE : NUnixNode::GetDataSize(node));
    out.AddLe(quint64{ 1 } + state.nodes + data.count - holes);
    for(int index = 0; index < 3; index++)
    {
        out.AddLe(time);
    }
    out.AddBytes(QByteArray(4 * sizeof(quint32), '\0')); // parts of seconds, and the version
    out.AddLe(node.IsDirectory() ? data.depth : 0);
    out.AddLe(quint64{ 0 }); // attributes and flags
    out.AddLe(node.parent ? GetNumber(*node.parent) : number);
    out.AddLe(static_cast<quint32>(name.size()));
    out.AddBytes(name);
    out.AddBytes(std::vector<quint8>(ADDRESS_PLACE - NAME_PLACE - static_cast<size_t>(name.size())));

    const NStreamKind kind = node.IsDirectory() ? HOT_NODE : WARM_NODE;
    NStream& stream = this->streams[kind];
    if(isInner)
    {
        out.AddLe(quint32{ 0 }); // the first place is not used
        stream.content.AddData(out.GetBytes());
        if(node.item->IsLink())
        {
            stream.content.AddData(node.item->linkTarget.toUtf8());
        }
        else
        {
            stream.content.AddFile(*node.item);
        }
        stream.content.AddZeros(BLOCK_SIZE - FOOTER_SIZE - stream.content.GetSize() % BLOCK_SIZE);
        out = {};
    }
    else
    {
        out.AddBytes(addresses.GetBytes());
    }
    AddFooter(out, number, number, 0, node.IsDirectory());
    stream.content.AddData(out.GetBytes());
    this->places[number] = { number, kind, static_cast<quint32>(stream.owners.size()) };
    stream.owners.push_back({ number, 0 });
}

// level: how many steps of node numbers are between this node and one with places of data
quint32 NF2fsLayout::AddNode(NTreeState& state, int level)
{
    const quint32 number = static_cast<quint32>(this->places.size());
    this->places.emplace_back();
    state.nodes++;
    const quint32 offset = state.nodes;
    NByteBuilder out;
    if(level == 0)
    {
        AddAddresses(out, state, number, NODE_ITEMS);
    }
    else
    {
        for(quint32 index = 0; index < NODE_ITEMS; index++)
        {
            out.AddLe(state.next < state.data.count ? AddNode(state, level - 1) : 0);
        }
    }
    const bool isFolder = state.data.stream == HOT_DATA;
    AddFooter(out, number, state.file, offset, isFolder);
    const NStreamKind kind = level > 0 ? COLD_NODE : isFolder ? HOT_NODE
                                                              : WARM_NODE;
    NStream& stream = this->streams[kind];
    this->places[number] = { state.file, kind, static_cast<quint32>(stream.owners.size()) };
    stream.content.AddData(out.GetBytes());
    stream.owners.push_back({ number, 0 });
    return number;
}

void NF2fsLayout::AddAddresses(NByteBuilder& out, NTreeState& state, quint32 node, quint32 count)
{
    NStream& stream = this->streams[state.data.stream];
    for(quint32 index = 0; index < count; index++)
    {
        quint32 address = 0;
        if(state.next < state.data.count)
        {
            const quint32 block = state.data.blocks.empty() ? state.data.first + state.next : state.data.blocks[state.next];
            if(block != HOLE)
            {
                address = GetAddress(state.data.stream, block);
                stream.owners[block] = { node, static_cast<quint16>(index) };
            }
            state.next++;
        }
        out.AddLe(address);
    }
}

void NF2fsLayout::AddFooter(NByteBuilder& out, quint32 node, quint32 file, quint32 offset, bool isFolder)
{
    constexpr unsigned OFFSET_SHIFT = 3;
    constexpr quint32 IS_COLD = 1;
    out.AddLe(node);
    out.AddLe(file);
    out.AddLe((offset << OFFSET_SHIFT) | (isFolder ? 0 : IS_COLD));
    out.AddLe(quint64{ 0 }); // the checkpoint
    out.AddLe(quint32{ 0 }); // the next node, which is only for repairs
}

quint32 NF2fsLayout::GetAddress(NStreamKind stream, quint32 index) const
{
    return this->mainStart + this->streams[stream].firstSegment * SEGMENT_BLOCKS + index;
}

// Some segments stay free, because the file system moves blocks there to clean others up. Finds out with which share the files have the most space.
void NF2fsLayout::SetSpare()
{
    constexpr quint32 MAX_PERCENT = 50;
    constexpr quint32 ALL = 100;
    this->spareSegments = std::numeric_limits<quint32>::max();
    for(quint32 percent = 1; percent <= MAX_PERCENT; percent++)
    {
        const quint32 reserved = 2 * (ALL / percent + 1) + STREAM_COUNT;
        const quint64 rest = this->mainSegments > reserved ? this->mainSegments - reserved : 0;
        const quint32 spare = reserved + DivideUp(rest * percent, ALL);
        if(spare < this->spareSegments)
        {
            this->spareSegments = spare;
            this->reservedSegments = reserved;
        }
    }
}

void NF2fsLayout::SetGeometry(quint64 size)
{
    constexpr quint64 SEGMENT_SIZE = quint64{ SEGMENT_BLOCKS } * BLOCK_SIZE;
    constexpr quint64 MAX_SEGMENTS = (1ULL << 32) / SEGMENT_BLOCKS - 2;
    constexpr quint32 MAX_BITMAP_SEGMENTS = 60; // whose bits fit in a checkpoint
    constexpr quint32 MIN_NODE_SHARE = 2;
    quint64 total = std::max<quint64>(size / SEGMENT_SIZE, 1) - 1;
    while(true)
    {
        if(total > MAX_SEGMENTS)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        const quint32 usage = DivideUp(total, quint64{ USAGE_ITEMS } * SEGMENT_BLOCKS);
        const quint32 neededNodes = DivideUp(this->places.size() * MIN_NODE_SHARE, quint64{ TABLE_ITEMS } * SEGMENT_BLOCKS);
        if(usage + neededNodes > MAX_BITMAP_SEGMENTS)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        const quint32 table = std::clamp(DivideUp(total * SEGMENT_BLOCKS, quint64{ TABLE_ITEMS } * SEGMENT_BLOCKS), neededNodes, MAX_BITMAP_SEGMENTS - usage);
        this->usageSegments = usage * 2;
        this->tableSegments = table * 2;
        this->summarySegments = DivideUp(total, SEGMENT_BLOCKS);
        const quint64 before = CHECKPOINT_SEGMENTS + this->usageSegments + this->tableSegments + this->summarySegments;
        this->mainSegments = total > before ? static_cast<quint32>(total - before) : 0;
        SetSpare();
        const quint64 needed = quint64{ this->usedSegments } + this->spareSegments;
        if(this->mainSegments > needed)
        {
            this->mainStart = static_cast<quint32>(FIRST_BLOCK + before * SEGMENT_BLOCKS);
            return;
        }
        total += needed + 1 - this->mainSegments;
    }
}

// How many blocks of a segment have data
quint32 NF2fsLayout::CountBlocks(quint32 segment) const
{
    const NStream& stream = this->streams[FindStream(segment)];
    const quint64 before = quint64{ segment - stream.firstSegment } * SEGMENT_BLOCKS;
    return static_cast<quint32>(std::min<quint64>(stream.owners.size() - before, SEGMENT_BLOCKS));
}

NF2fsLayout::NStreamKind NF2fsLayout::FindStream(quint32 segment) const
{
    size_t kind = STREAM_COUNT - 1;
    while(this->streams[kind].firstSegment > segment)
    {
        kind--;
    }
    return static_cast<NStreamKind>(kind);
}

void NF2fsLayout::AddSuper()
{
    constexpr quint64 SUPER_OFFSET = 1024;
    constexpr quint16 MAJOR_VERSION = 1;
    constexpr quint16 MINOR_VERSION = 16;
    constexpr std::array<quint32, 6> SHIFTS{ 9, 3, 12, 9, 1, 1 }; // sectors, blocks, segments, sections, and zones
    constexpr size_t SUPER_SIZE = 3072;
    const quint32 segments = CHECKPOINT_SEGMENTS + this->usageSegments + this->tableSegments + this->summarySegments + this->mainSegments;
    NByteBuilder super;
    super.AddLe(MAGIC);
    super.AddLe(MAJOR_VERSION);
    super.AddLe(MINOR_VERSION);
    for(const quint32 value : SHIFTS)
    {
        super.AddLe(value);
    }
    super.AddLe(quint32{ 0 }); // no sum
    super.AddLe((quint64{ segments } + 1) * SEGMENT_BLOCKS);
    super.AddLe(this->mainSegments); // sections
    super.AddLe(segments);
    super.AddLe(CHECKPOINT_SEGMENTS);
    super.AddLe(this->usageSegments);
    super.AddLe(this->tableSegments);
    super.AddLe(this->summarySegments);
    super.AddLe(this->mainSegments);
    super.AddLe(FIRST_BLOCK);
    quint32 start = FIRST_BLOCK;
    for(const quint32 area : { CHECKPOINT_SEGMENTS, this->usageSegments, this->tableSegments, this->summarySegments, this->mainSegments })
    {
        super.AddLe(start);
        start += area * SEGMENT_BLOCKS;
    }
    super.AddLe(ROOT);
    super.AddLe(quint32{ 1 }); // inodes for the nodes and for these tables
    super.AddLe(quint32{ 2 });
    super.AddBytes(QUuid::createUuid().toRfc4122());
    super.AddBytes(std::vector<quint8>(SUPER_SIZE - super.GetBytes().size()));
    for(int copy = 0; copy < 2; copy++)
    {
        this->layout.AddZeros(SUPER_OFFSET);
        this->layout.AddData(super.GetBytes());
    }
    this->layout.AddZeros(quint64{ FIRST_BLOCK } * BLOCK_SIZE - this->layout.GetSize());
}

// The state of everything at one time. The one with the higher version counts.
void NF2fsLayout::AddCheckpoint(quint64 version)
{
    constexpr quint32 WAS_UNMOUNTED = 1;
    constexpr size_t PLACES = 8; // for segments of each kind
    constexpr size_t KINDS = STREAM_COUNT / 2;
    constexpr quint32 SUM_PLACE = BLOCK_SIZE - sizeof(quint32);
    constexpr quint32 BLOCKS = 2 + STREAM_COUNT; // this one at the start and the end, and the summaries between them
    constexpr quint32 BITS = SEGMENT_BLOCKS / 8; // a bit for each block of a table
    quint64 usedBlocks = 0;
    quint32 usedNodes = 0;
    for(size_t kind = 0; kind < STREAM_COUNT; kind++)
    {
        usedBlocks += this->streams[kind].owners.size();
        usedNodes += kind >= HOT_NODE ? static_cast<quint32>(this->streams[kind].owners.size()) : 0;
    }
    NByteBuilder out;
    out.AddLe(version);
    out.AddLe(quint64{ this->mainSegments - this->spareSegments } * SEGMENT_BLOCKS);
    out.AddLe(usedBlocks);
    out.AddLe(this->reservedSegments);
    out.AddLe(this->spareSegments);
    out.AddLe(this->mainSegments - this->usedSegments);
    for(const size_t first : { size_t{ HOT_NODE }, size_t{ HOT_DATA } })
    {
        for(size_t index = 0; index < PLACES; index++)
        {
            const NStream& stream = this->streams[first + std::min(index, KINDS - 1)];
            out.AddLe(index < KINDS ? stream.firstSegment + CountSegments(stream) - 1 : 0xFFFFFFFF);
        }
        for(size_t index = 0; index < PLACES; index++)
        {
            out.AddLe(static_cast<quint16>(index < KINDS ? this->streams[first + index].owners.size() % SEGMENT_BLOCKS : 0));
        }
    }
    out.AddLe(WAS_UNMOUNTED);
    out.AddLe(BLOCKS);
    out.AddLe(quint32{ 1 }); // where the summaries start
    out.AddLe(usedNodes);
    out.AddLe(static_cast<quint32>(this->files.size()));
    out.AddLe(static_cast<quint32>(this->places.size())); // the next number
    out.AddLe(this->usageSegments / 2 * BITS);
    out.AddLe(this->tableSegments / 2 * BITS);
    out.AddLe(SUM_PLACE);
    out.AddBytes(std::vector<quint8>(SUM_PLACE - out.GetBytes().size()));
    out.AddLe(~NCrc32::Update(~MAGIC, out.GetBytes().data(), out.GetBytes().size()));
    this->layout.AddData(out.GetBytes());
    for(const NStream& stream : this->streams)
    {
        this->layout.AddData(MakeSummary(stream.firstSegment + CountSegments(stream) - 1));
    }
    this->layout.AddData(out.GetBytes());
    this->layout.Align(quint64{ SEGMENT_BLOCKS } * BLOCK_SIZE);
}

// Which blocks of each segment have data
void NF2fsLayout::AddUsage()
{
    constexpr unsigned KIND_SHIFT = 10;
    constexpr size_t ITEM_BYTES = 74;
    NByteBuilder table;
    for(quint32 segment = 0; segment < this->usedSegments; segment++)
    {
        const quint32 count = CountBlocks(segment);
        std::array<quint8, SEGMENT_BLOCKS / 8> bits{};
        for(quint32 block = 0; block < count; block++)
        {
            bits[block / 8] |= static_cast<quint8>(0x80 >> block % 8);
        }
        const size_t start = table.GetBytes().size();
        table.AddLe(static_cast<quint16>(count | (static_cast<quint32>(FindStream(segment)) << KIND_SHIFT)));
        table.AddBytes(bits);
        table.AddBytes(std::vector<quint8>(ITEM_BYTES - (table.GetBytes().size() - start)));
        if(segment % USAGE_ITEMS == USAGE_ITEMS - 1)
        {
            table.Pad(BLOCK_SIZE);
        }
    }
    this->layout.AddData(table.GetBytes());
    this->layout.AddZeros(quint64{ this->usageSegments } * SEGMENT_BLOCKS * BLOCK_SIZE - table.GetBytes().size());
}

void NF2fsLayout::AddNodeTable()
{
    const quint64 end = this->layout.GetSize() + quint64{ this->tableSegments } * SEGMENT_BLOCKS * BLOCK_SIZE;
    NByteBuilder table;
    for(quint32 number = 0; number < this->places.size(); number++)
    {
        const NPlace& place = this->places[number];
        const bool isReserved = number < ROOT;
        table.AddU8(0);
        table.AddLe(isReserved ? number : place.file);
        table.AddLe(isReserved ? (number > 0 ? 1U : 0U) : GetAddress(place.stream, place.index));
        if(number % TABLE_ITEMS == TABLE_ITEMS - 1)
        {
            table.Pad(BLOCK_SIZE);
        }
        // Each segment has its copy behind it.
        if(number % (TABLE_ITEMS * SEGMENT_BLOCKS) == TABLE_ITEMS * SEGMENT_BLOCKS - 1)
        {
            this->layout.AddData(table.GetBytes());
            this->layout.AddZeros(table.GetBytes().size());
            table = {};
        }
    }
    this->layout.AddData(table.GetBytes());
    this->layout.AddZeros(end - this->layout.GetSize());
}

void NF2fsLayout::AddSummaries()
{
    for(quint32 segment = 0; segment < this->usedSegments; segment++)
    {
        this->layout.AddData(MakeSummary(segment));
    }
    this->layout.AddZeros((quint64{ this->summarySegments } * SEGMENT_BLOCKS - this->usedSegments) * BLOCK_SIZE);
}

// The owners of all blocks of a segment
std::vector<quint8> NF2fsLayout::MakeSummary(quint32 segment) const
{
    constexpr size_t KIND_PLACE = 4091;
    const NStreamKind kind = FindStream(segment);
    const NStream& stream = this->streams[kind];
    const size_t start = size_t{ segment - stream.firstSegment } * SEGMENT_BLOCKS;
    NByteBuilder out;
    for(size_t index = start; index < start + CountBlocks(segment); index++)
    {
        out.AddLe(stream.owners[index].node);
        out.AddU8(0);
        out.AddLe(stream.owners[index].place);
    }
    std::vector<quint8> bytes = out.GetBytes();
    bytes.resize(BLOCK_SIZE);
    bytes[KIND_PLACE] = kind >= HOT_NODE ? 1 : 0;
    return bytes;
}

}
