#include "NUfsLayout.h"

#include <QRandomGenerator>

#include "NArchiveError.h"
#include "NCrc32c.h"
#include "NUnixNode.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 BLOCK_SIZE = 32768;
constexpr quint64 FRAGMENT_SIZE = 4096;
constexpr quint64 BLOCK_FRAGMENTS = BLOCK_SIZE / FRAGMENT_SIZE;
constexpr quint64 SUPER_OFFSET = 65536;
constexpr quint64 SUPER_SIZE = 1376;
constexpr quint64 INODE_SIZE = 256;
constexpr quint64 BLOCK_INODES = BLOCK_SIZE / INODE_SIZE;
constexpr quint64 BLOCK_PLACES = BLOCK_SIZE / sizeof(quint64);
constexpr quint64 ROOT = 2;

// The start of each group in fragments. Only the first one has something else before the copy of the superblock.
constexpr quint64 COPY_START = 24;
constexpr quint64 STATE_START = 32;
constexpr quint64 INODE_START = 40;

constexpr quint64 MAX_GROUP_FRAGMENTS = 163840;
constexpr quint64 MAX_GROUP_INODES = 75776; // for which the state of a group fits in a block
constexpr quint32 RUN_COUNT = 16;           // lengths of free blocks that are counted
constexpr quint64 STATE_HEADER_SIZE = 168;
constexpr quint64 SUMMARY_ITEM = 16;
constexpr quint32 MIN_FREE = 8; // percent
constexpr quint64 ALL = 100;

[[nodiscard]] constexpr quint64 DivideUp(quint64 value, quint64 unit)
{
    return (value + unit - 1) / unit;
}

[[nodiscard]] constexpr quint64 AlignUp(quint64 value, quint64 unit)
{
    return DivideUp(value, unit) * unit;
}

// Puts the sum of the data into it.
void SetSum(std::vector<quint8>& data, size_t place)
{
    const quint32 sum = ~NCrc32c::Update(0, data.data(), data.size());
    qToLittleEndian(sum, data.data() + place);
}

}

NUfsLayout::NUfsLayout(const QList<NPackItem>& items, quint64 size)
    : tree(items)
    , time(QDateTime::currentSecsSinceEpoch())
    , id{ static_cast<quint32>(time), QRandomGenerator::global()->generate() }
    , inodes(tree.GetNodes().size())
{
    MakeFolders();
    SetGeometry(size);
    CountGroups();
    Write();
}

const NPackLayout& NUfsLayout::GetLayout() const
{
    return this->layout;
}

void NUfsLayout::MakeFolders()
{
    constexpr qsizetype SECTOR_SIZE = 512;
    constexpr quint8 KIND_FOLDER = 4;
    constexpr quint8 KIND_FILE = 8;
    constexpr quint8 KIND_LINK = 10;
    constexpr size_t ALIGNMENT = 4;
    constexpr qsizetype HEADER_SIZE = 8;
    for(const std::unique_ptr<NPackNode>& node : this->tree.GetNodes())
    {
        NInode& inode = this->inodes[node->index];
        if(!node->IsDirectory())
        {
            inode.data = node->item->IsLink() ? node->item->linkTarget.toUtf8() : QByteArray();
            inode.size = NUnixNode::GetDataSize(*node);
            continue;
        }
        qsizetype last = 0; // the item that gets the rest of its sector
        const auto endSector = [&inode, &last]
        {
            constexpr qsizetype SIZE_PLACE = 4;
            const qsizetype end = static_cast<qsizetype>(AlignUp(static_cast<quint64>(inode.data.size()), SECTOR_SIZE));
            qToLittleEndian(static_cast<quint16>(end - last), inode.data.data() + last + SIZE_PLACE);
            inode.data.resize(end, '\0');
        };
        const auto add = [&](const QByteArray& name, const NPackNode& target)
        {
            NByteBuilder item;
            item.AddLe(static_cast<quint32>(ROOT + target.index));
            item.AddLe(static_cast<quint16>(AlignUp(static_cast<quint64>(HEADER_SIZE + name.size() + 1), ALIGNMENT)));
            item.AddU8(target.IsDirectory() ? KIND_FOLDER : target.item->IsLink() ? KIND_LINK
                                                                                  : KIND_FILE);
            item.AddU8(static_cast<quint8>(name.size()));
            item.AddBytes(name);
            item.AddU8(0);
            item.Pad(ALIGNMENT);
            const qsizetype size = static_cast<qsizetype>(item.GetBytes().size());
            if(inode.data.size() % SECTOR_SIZE + size > SECTOR_SIZE || (inode.data.size() % SECTOR_SIZE == 0 && !inode.data.isEmpty()))
            {
                endSector();
            }
            last = inode.data.size();
            inode.data.append(item.GetBytes());
        };
        add(QByteArrayLiteral("."), *node);
        add(QByteArrayLiteral(".."), node->parent ? *node->parent : *node);
        for(const NPackNode* child : node->children)
        {
            add(NUnixNode::GetName(*child), *child);
        }
        endSector();
        inode.size = static_cast<quint64>(inode.data.size());
    }
}

quint64 NUfsLayout::EstimateFragments() const
{
    quint64 count = 0;
    for(const NInode& inode : this->inodes)
    {
        const quint64 blocks = inode.size / BLOCK_SIZE;
        count += DivideUp(inode.size, FRAGMENT_SIZE) + (blocks > DIRECT_COUNT ? (blocks / BLOCK_PLACES + 2) * BLOCK_FRAGMENTS : 0);
    }
    return count;
}

void NUfsLayout::SetGeometry(quint64 size)
{
    constexpr quint64 FRAGMENTS_PER_INODE = 2;
    constexpr quint64 SPARE_INODES = 64;
    constexpr quint64 GROWTH = 32; // parts of the volume
    constexpr quint64 MIN_GROUP_DATA = 64;
    const quint64 inodeCount = this->inodes.size() + ROOT + SPARE_INODES;
    if(inodeCount > std::numeric_limits<quint32>::max() / 2)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    const quint64 needed = EstimateFragments();
    quint64 wanted = std::max(size / FRAGMENT_SIZE, needed + needed * 2 * MIN_FREE / ALL);
    while(true)
    {
        this->groupCount = std::max(DivideUp(wanted, MAX_GROUP_FRAGMENTS), DivideUp(inodeCount, MAX_GROUP_INODES));
        const quint64 share = this->groupCount == 1 ? wanted : MAX_GROUP_FRAGMENTS;
        this->groupInodes = std::min(AlignUp(std::max(share / FRAGMENTS_PER_INODE, DivideUp(inodeCount, this->groupCount)), BLOCK_INODES), MAX_GROUP_INODES);
        this->dataStart = INODE_START + this->groupInodes * INODE_SIZE / FRAGMENT_SIZE;
        this->summarySize = AlignUp(this->groupCount * SUMMARY_ITEM, FRAGMENT_SIZE);
        const quint64 minGroup = this->dataStart + this->summarySize / FRAGMENT_SIZE + MIN_GROUP_DATA;
        if(this->groupCount == 1)
        {
            this->fragmentCount = AlignUp(std::max(wanted, minGroup), BLOCK_FRAGMENTS);
            this->groupFragments = this->fragmentCount;
        }
        else
        {
            // The last group has to be large enough for its own state.
            this->groupFragments = MAX_GROUP_FRAGMENTS;
            this->fragmentCount = AlignUp(std::max(wanted, (this->groupCount - 1) * MAX_GROUP_FRAGMENTS + minGroup), BLOCK_FRAGMENTS);
        }
        AllocateAll();
        if(this->next <= this->fragmentCount)
        {
            return;
        }
        wanted = std::max(this->fragmentCount + this->fragmentCount / GROWTH, this->next);
    }
}

quint64 NUfsLayout::Allocate(quint64 count)
{
    if(this->next % BLOCK_FRAGMENTS + count > BLOCK_FRAGMENTS)
    {
        this->next = AlignUp(this->next, BLOCK_FRAGMENTS);
    }
    if(this->next % this->groupFragments == COPY_START)
    {
        this->next += this->dataStart - COPY_START;
    }
    const quint64 place = this->next;
    this->next += count;
    return place;
}

// What fits into the rest of a block goes there, so that little space is lost.
void NUfsLayout::AllocateAll()
{
    this->pieces.clear();
    this->next = this->dataStart + this->summarySize / FRAGMENT_SIZE;
    std::vector<const NPackNode*> large;
    std::vector<const NPackNode*> small;
    for(const std::unique_ptr<NPackNode>& node : this->tree.GetNodes())
    {
        constexpr quint64 MAX_SHORT_LINK = (DIRECT_COUNT + LEVEL_COUNT) * sizeof(quint64);
        NInode& inode = this->inodes[node->index];
        inode.places = {};
        inode.fragments = 0;
        const bool isShortLink = !node->IsDirectory() && node->item->IsLink() && inode.size < MAX_SHORT_LINK;
        if(inode.size > 0 && !isShortLink)
        {
            (inode.size >= BLOCK_SIZE ? large : small).push_back(node.get());
        }
    }
    auto nextSmall = small.begin();
    for(const NPackNode* node : large)
    {
        AllocateFile(*node);
        while(nextSmall != small.end() && this->next % BLOCK_FRAGMENTS != 0 && this->next % BLOCK_FRAGMENTS + DivideUp(this->inodes[(*nextSmall)->index].size, FRAGMENT_SIZE) <= BLOCK_FRAGMENTS)
        {
            AllocateFile(**nextSmall);
            ++nextSmall;
        }
    }
    for(; nextSmall != small.end(); ++nextSmall)
    {
        AllocateFile(**nextSmall);
    }
}

void NUfsLayout::AllocateFile(const NPackNode& node)
{
    NInode& inode = this->inodes[node.index];
    const quint64 blocks = DivideUp(inode.size, BLOCK_SIZE);
    quint64 offset = 0;
    for(size_t index = 0; index < std::min<quint64>(blocks, DIRECT_COUNT); index++)
    {
        // Only files without lists of places end in a fragment.
        const quint64 count = blocks <= DIRECT_COUNT ? std::min(DivideUp(inode.size - offset, FRAGMENT_SIZE), BLOCK_FRAGMENTS) : BLOCK_FRAGMENTS;
        inode.places[index] = Allocate(count);
        AddData(node, inode.places[index], count, offset);
        offset += BLOCK_SIZE;
    }
    for(size_t level = 0; level < LEVEL_COUNT && offset < inode.size; level++)
    {
        inode.places[DIRECT_COUNT + level] = AllocateTree(node, static_cast<int>(level) + 1, offset);
    }
    if(offset < inode.size)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
}

quint64 NUfsLayout::AllocateTree(const NPackNode& node, int level, quint64& offset)
{
    NInode& inode = this->inodes[node.index];
    const quint64 place = Allocate(BLOCK_FRAGMENTS);
    if(level == 0)
    {
        AddData(node, place, BLOCK_FRAGMENTS, offset);
        offset += BLOCK_SIZE;
        return place;
    }
    inode.fragments += BLOCK_FRAGMENTS;
    const size_t index = this->pieces.size();
    this->pieces.push_back({ place, BLOCK_FRAGMENTS, nullptr, 0, std::vector<quint64>(BLOCK_PLACES) });
    for(size_t child = 0; child < BLOCK_PLACES && offset < inode.size; child++)
    {
        const quint64 childPlace = AllocateTree(node, level - 1, offset);
        this->pieces[index].places[child] = childPlace;
    }
    return place;
}

void NUfsLayout::AddData(const NPackNode& node, quint64 fragment, quint64 count, quint64 offset)
{
    this->inodes[node.index].fragments += count;
    if(!this->pieces.empty() && this->pieces.back().node == &node && this->pieces.back().fragment + this->pieces.back().count == fragment)
    {
        this->pieces.back().count += count;
        return;
    }
    this->pieces.push_back({ fragment, count, &node, offset, {} });
}

quint64 NUfsLayout::GetGroupSize(quint64 group) const
{
    return std::min(this->groupFragments, this->fragmentCount - group * this->groupFragments);
}

void NUfsLayout::CountGroups()
{
    this->used.assign(static_cast<size_t>(this->fragmentCount), false);
    const auto mark = [this](quint64 start, quint64 count)
    {
        std::fill_n(this->used.begin() + static_cast<ptrdiff_t>(start), count, true);
    };
    mark(0, this->dataStart + this->summarySize / FRAGMENT_SIZE);
    for(quint64 group = 1; group < this->groupCount; group++)
    {
        mark(group * this->groupFragments + COPY_START, this->dataStart - COPY_START);
    }
    for(const NPiece& piece : this->pieces)
    {
        mark(piece.fragment, piece.count);
    }
    this->groups.assign(static_cast<size_t>(this->groupCount), {});
    for(quint64 group = 0; group < this->groupCount; group++)
    {
        NGroupState& state = this->groups[group];
        const quint64 start = group * this->groupFragments;
        for(quint64 block = start; block < start + GetGroupSize(group); block += BLOCK_FRAGMENTS)
        {
            const auto first = this->used.begin() + static_cast<ptrdiff_t>(block);
            const quint32 free = static_cast<quint32>(std::count(first, first + BLOCK_FRAGMENTS, false));
            state.freeBlocks += free == BLOCK_FRAGMENTS ? 1 : 0;
            state.freeFragments += free < BLOCK_FRAGMENTS ? free : 0;
        }
        const quint64 before = group * this->groupInodes;
        const quint64 inodeCount = this->inodes.size() + ROOT;
        state.freeInodes = static_cast<quint32>(this->groupInodes - std::min(inodeCount - std::min(before, inodeCount), this->groupInodes));
    }
    for(const std::unique_ptr<NPackNode>& node : this->tree.GetNodes())
    {
        this->groups[(node->index + ROOT) / this->groupInodes].folders += node->IsDirectory() ? 1 : 0;
    }
}

// The size of the state of a group
quint64 NUfsLayout::GetStateSize() const
{
    const quint64 size = AlignUp(STATE_HEADER_SIZE + sizeof(quint32) + DivideUp(this->groupInodes, 8) + DivideUp(this->groupFragments, 8) + RUN_COUNT * sizeof(quint32) + DivideUp(this->groupFragments / BLOCK_FRAGMENTS, 8), FRAGMENT_SIZE);
    return size;
}

std::vector<quint8> NUfsLayout::MakeSuper() const
{
    constexpr quint32 MAGIC = 0x19540119;
    constexpr quint32 HAS_SUMS = 0x200;
    constexpr quint32 ALL_SUMS = 7;
    constexpr quint32 MAX_RUN = 32;
    constexpr quint32 FILE_SIZE = 16384; // what the volume is made for
    constexpr quint32 FOLDER_FILES = 64;
    constexpr quint32 MAX_SHORT_LINK = 120;
    constexpr size_t SUM_PLACE = 1304;
    constexpr quint32 BLOCK_SHIFT = 15;
    constexpr quint32 FRAGMENT_SHIFT = 12;
    constexpr quint8 WAS_CONVERTED = 0x80;
    const quint64 summaryFragments = this->summarySize / FRAGMENT_SIZE;
    std::vector<quint8> super(static_cast<size_t>(FRAGMENT_SIZE));
    const auto set32 = [&super](size_t place, quint64 value)
    {
        qToLittleEndian(static_cast<quint32>(value), super.data() + place);
    };
    const auto set64 = [&super](size_t place, quint64 value)
    {
        qToLittleEndian(value, super.data() + place);
    };
    set32(8, COPY_START);
    set32(12, STATE_START);
    set32(16, INODE_START);
    set32(20, this->dataStart);
    set32(44, this->groupCount);
    set32(48, BLOCK_SIZE);
    set32(52, FRAGMENT_SIZE);
    set32(56, BLOCK_FRAGMENTS);
    set32(60, MIN_FREE);
    set32(72, ~(BLOCK_SIZE - 1));
    set32(76, ~(FRAGMENT_SIZE - 1));
    set32(80, BLOCK_SHIFT);
    set32(84, FRAGMENT_SHIFT);
    set32(88, MAX_RUN);
    set32(92, BLOCK_PLACES);
    set32(96, BLOCK_SHIFT - FRAGMENT_SHIFT);
    set32(100, 3); // from fragments to sectors
    set32(104, FRAGMENT_SIZE);
    set32(116, BLOCK_PLACES);
    set32(120, BLOCK_INODES);
    set32(144, this->id[0]);
    set32(148, this->id[1]);
    set32(156, this->summarySize);
    set32(160, GetStateSize());
    set32(184, this->groupInodes);
    set32(188, this->groupFragments);
    super[209] = 1; // clean
    super[211] = WAS_CONVERTED;
    set32(860, BLOCK_SIZE);
    set64(872, this->fragmentCount);
    set64(880, this->groupFragments * MIN_FREE / (2 * ALL) / BLOCK_FRAGMENTS * BLOCK_FRAGMENTS);
    set64(992, SUPER_OFFSET);
    set64(1000, SUPER_OFFSET);
    NGroupState sum;
    quint64 freeInodes = 0;
    quint64 freeBlocks = 0;
    for(const NGroupState& state : this->groups)
    {
        sum.folders += state.folders;
        sum.freeFragments += state.freeFragments;
        freeInodes += state.freeInodes;
        freeBlocks += state.freeBlocks;
    }
    set64(1008, sum.folders);
    set64(1016, freeBlocks);
    set64(1024, freeInodes);
    set64(1032, sum.freeFragments);
    set64(1072, static_cast<quint64>(this->time));
    set64(1080, this->fragmentCount);
    set64(1088, this->fragmentCount - COPY_START - this->groupCount * (this->dataStart - COPY_START) - summaryFragments);
    set64(1096, this->dataStart);
    set32(1196, FILE_SIZE);
    set32(1200, FOLDER_FILES);
    set32(1308, ALL_SUMS);
    set32(1312, HAS_SUMS);
    set32(1316, RUN_COUNT);
    set32(1320, MAX_SHORT_LINK);
    quint64 maxSize = BLOCK_SIZE * DIRECT_COUNT - 1;
    quint64 levelSize = BLOCK_SIZE;
    for(size_t level = 0; level < LEVEL_COUNT; level++)
    {
        levelSize *= BLOCK_PLACES;
        maxSize += levelSize;
    }
    set64(1328, maxSize);
    set64(1336, BLOCK_SIZE - 1);
    set64(1344, FRAGMENT_SIZE - 1);
    set32(SUPER_SIZE - sizeof(quint32), MAGIC);
    SetSum(super, SUM_PLACE);
    return super;
}

// Which inodes and fragments of a group are free, and how many blocks without a gap
std::vector<quint8> NUfsLayout::MakeGroup(quint64 group)
{
    constexpr quint32 MAGIC = 0x090255;
    constexpr size_t SUM_PLACE = 132;
    constexpr size_t RUNS_PLACE = 52;
    constexpr size_t TIME_PLACE = 136;
    const quint64 start = group * this->groupFragments;
    const quint64 size = GetGroupSize(group);
    const NGroupState& state = this->groups[group];
    const quint32 usedInodes = static_cast<quint32>(this->groupInodes) - state.freeInodes;
    const size_t inodeMap = STATE_HEADER_SIZE;
    const size_t fragmentMap = inodeMap + DivideUp(this->groupInodes, 8);
    const size_t runCounts = AlignUp(fragmentMap + DivideUp(this->groupFragments, 8), sizeof(quint32)) - sizeof(quint32);
    const size_t blockMap = runCounts + (RUN_COUNT + 1) * sizeof(quint32);
    std::vector<quint8> data(static_cast<size_t>(GetStateSize()));
    const auto set32 = [&data](size_t place, quint64 value)
    {
        qToLittleEndian(static_cast<quint32>(value), data.data() + place);
    };
    const auto addTo = [&data](size_t place)
    {
        qToLittleEndian(qFromLittleEndian<quint32>(data.data() + place) + 1, data.data() + place);
    };
    set32(4, MAGIC);
    set32(12, group);
    set32(20, size);
    set32(24, state.folders);
    set32(28, state.freeBlocks);
    set32(32, state.freeInodes);
    set32(36, state.freeFragments);
    set32(92, inodeMap);
    set32(96, fragmentMap);
    set32(100, blockMap + DivideUp(this->groupFragments / BLOCK_FRAGMENTS, 8));
    set32(104, runCounts);
    set32(108, blockMap);
    set32(112, size / BLOCK_FRAGMENTS);
    set32(116, this->groupInodes);
    set32(120, std::min(AlignUp(std::max<quint64>(usedInodes, 2 * BLOCK_INODES), BLOCK_INODES), this->groupInodes));
    qToLittleEndian(this->time, data.data() + TIME_PLACE);
    for(quint32 inode = 0; inode < usedInodes; inode++)
    {
        data[inodeMap + inode / 8] |= static_cast<quint8>(1 << inode % 8);
    }
    quint32 blockRun = 0;
    const auto endBlocks = [&]
    {
        if(blockRun > 0)
        {
            addTo(runCounts + std::min(blockRun, RUN_COUNT) * sizeof(quint32));
        }
        blockRun = 0;
    };
    for(quint64 block = 0; block < size / BLOCK_FRAGMENTS; block++)
    {
        quint32 run = 0;
        quint32 freeCount = 0;
        std::array<quint32, BLOCK_FRAGMENTS + 1> runs{};
        for(quint64 fragment = block * BLOCK_FRAGMENTS; fragment < (block + 1) * BLOCK_FRAGMENTS; fragment++)
        {
            if(this->used[static_cast<size_t>(start + fragment)])
            {
                runs[run]++;
                run = 0;
                continue;
            }
            data[fragmentMap + fragment / 8] |= static_cast<quint8>(1 << fragment % 8);
            run++;
            freeCount++;
        }
        runs[run]++;
        if(freeCount == BLOCK_FRAGMENTS)
        {
            data[blockMap + block / 8] |= static_cast<quint8>(1 << block % 8);
            blockRun++;
            continue;
        }
        endBlocks();
        for(size_t length = 1; length < BLOCK_FRAGMENTS; length++)
        {
            for(quint32 count = 0; count < runs[length]; count++)
            {
                addTo(RUNS_PLACE + length * sizeof(quint32));
            }
        }
    }
    endBlocks();
    SetSum(data, SUM_PLACE);
    return data;
}

std::vector<quint8> NUfsLayout::MakeInodes(quint64 group) const
{
    const quint64 first = group * this->groupInodes;
    const quint64 end = this->inodes.size() + ROOT;
    NByteBuilder table;
    for(quint64 number = first; number < first + this->groupInodes && (number < AlignUp(end, BLOCK_INODES) || number < first + 2 * BLOCK_INODES); number++)
    {
        AddInode(table, number >= ROOT && number < end ? this->tree.GetNodes()[static_cast<size_t>(number - ROOT)].get() : nullptr);
    }
    return table.GetBytes();
}

// node: nothing for an inode that is free
void NUfsLayout::AddInode(NByteBuilder& table, const NPackNode* node) const
{
    constexpr size_t DEPTH_PLACE = 240;
    constexpr size_t SUM_PLACE = 244;
    constexpr size_t PLACES_START = 112;
    constexpr quint64 FRAGMENT_SECTORS = FRAGMENT_SIZE / 512;
    NByteBuilder out;
    if(node)
    {
        const NInode& inode = this->inodes[node->index];
        const quint32 links = NUnixNode::GetLinkCount(*node);
        if(links > std::numeric_limits<quint16>::max() / 2)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        out.AddLe(static_cast<quint16>(NUnixNode::GetMode(*node)));
        out.AddLe(static_cast<quint16>(links));
        out.AddLe(quint64{ 0 }); // owner and group
        out.AddLe(quint32{ 0 });
        out.AddLe(inode.size);
        out.AddLe(inode.fragments * FRAGMENT_SECTORS);
        for(int index = 0; index < 4; index++) // read, changed, changed here, made
        {
            out.AddLe(static_cast<quint64>(NUnixNode::GetTime(*node)));
        }
        out.AddBytes(std::vector<quint8>(PLACES_START - out.GetBytes().size()));
        if(inode.fragments == 0)
        {
            out.AddBytes(inode.data); // a short link
        }
        else
        {
            for(const quint64 place : inode.places)
            {
                out.AddLe(place);
            }
        }
    }
    std::vector<quint8> bytes = out.GetBytes();
    bytes.resize(INODE_SIZE);
    if(node && node->IsDirectory())
    {
        quint32 depth = 0;
        for(const NPackNode* parent = node->parent; parent; parent = parent->parent)
        {
            depth++;
        }
        qToLittleEndian(depth, bytes.data() + DEPTH_PLACE);
    }
    SetSum(bytes, SUM_PLACE);
    table.AddBytes(bytes);
}

void NUfsLayout::Write()
{
    this->layout.AddZeros(SUPER_OFFSET);
    this->layout.AddData(MakeSuper());
    WriteUntil(COPY_START);
    WriteGroup(0);
    NByteBuilder summary;
    for(const NGroupState& state : this->groups)
    {
        summary.AddLe(state.folders);
        summary.AddLe(state.freeBlocks);
        summary.AddLe(state.freeInodes);
        summary.AddLe(state.freeFragments);
    }
    this->layout.AddData(summary.GetBytes());
    this->layout.Align(FRAGMENT_SIZE);
    quint64 group = 1;
    const auto writeGroups = [this, &group](quint64 end)
    {
        while(group < this->groupCount && group * this->groupFragments + COPY_START < end)
        {
            WriteUntil(group * this->groupFragments + COPY_START);
            WriteGroup(group);
            group++;
        }
    };
    for(const NPiece& piece : this->pieces)
    {
        writeGroups(piece.fragment);
        WriteUntil(piece.fragment);
        WritePiece(piece);
    }
    writeGroups(this->fragmentCount);
    WriteUntil(this->fragmentCount);
}

void NUfsLayout::WriteUntil(quint64 fragment)
{
    this->layout.AddZeros(fragment * FRAGMENT_SIZE - this->layout.GetSize());
}

void NUfsLayout::WritePiece(const NPiece& piece)
{
    if(!piece.node)
    {
        NByteBuilder list;
        for(const quint64 place : piece.places)
        {
            list.AddLe(place);
        }
        this->layout.AddData(list.GetBytes());
        return;
    }
    const NInode& inode = this->inodes[piece.node->index];
    const quint64 size = std::min(inode.size - piece.offset, piece.count * FRAGMENT_SIZE);
    if(inode.data.isEmpty())
    {
        this->layout.AddPart(*piece.node->item, piece.offset, size);
    }
    else
    {
        this->layout.AddData(inode.data.sliced(static_cast<qsizetype>(piece.offset), static_cast<qsizetype>(size)));
    }
    this->layout.Align(FRAGMENT_SIZE);
}

void NUfsLayout::WriteGroup(quint64 group)
{
    const quint64 start = group * this->groupFragments;
    this->layout.AddData(MakeSuper());
    WriteUntil(start + STATE_START);
    this->layout.AddData(MakeGroup(group));
    WriteUntil(start + INODE_START);
    this->layout.AddData(MakeInodes(group));
    WriteUntil(start + this->dataStart);
}

}
