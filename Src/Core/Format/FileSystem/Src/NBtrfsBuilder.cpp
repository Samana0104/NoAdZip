#include "NBtrfsBuilder.h"

#include <QUuid>

#include "NArchiveError.h"
#include "NBlockCompressor.h"
#include "NChunkPacker.h"
#include "NCrc32c.h"
#include "NDiskLayout.h"
#include "NFileWriter.h"
#include "NUnixNode.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 MEGABYTE = 1024 * 1024;
constexpr quint64 GIGABYTE = 1024 * MEGABYTE;
constexpr quint64 SECTOR_SIZE = 4096;
constexpr quint64 NODE_SIZE = NBtrfsTree::NODE_SIZE;
constexpr quint64 GENERATION = NBtrfsTree::GENERATION;
constexpr size_t PIECE_SIZE = 128 * 1024; // that is packed at once
constexpr quint64 MAX_INNER_SIZE = 2048;  // of files that are in the tree
constexpr quint64 MAX_EXTENT = 128 * MEGABYTE;

// Three kinds of areas in this order
constexpr quint64 SYSTEM_START = MEGABYTE;
constexpr quint64 SYSTEM_SIZE = 4 * MEGABYTE;
constexpr quint64 DATA_START = SYSTEM_START + SYSTEM_SIZE;
constexpr quint64 CHUNK_SIZE = GIGABYTE;
constexpr quint64 DATA_KIND = 1;
constexpr quint64 SYSTEM_KIND = 2;
constexpr quint64 NODE_KIND = 4;

constexpr quint64 SUPER_OFFSET = 64 * 1024;
constexpr std::array<quint64, 2> SUPER_COPIES{ 64 * MEGABYTE, 256 * GIGABYTE };
constexpr quint64 SUPER_AREA = 64 * 1024;

constexpr quint64 MAIN_TREE = 1;
constexpr quint64 EXTENT_TREE = 2;
constexpr quint64 CHUNK_TREE = 3;
constexpr quint64 DEVICE_TREE = 4;
constexpr quint64 FILE_TREE = 5;
constexpr quint64 MAIN_FOLDER = 6;
constexpr quint64 SUM_TREE = 7;
constexpr quint64 MOVE_TREE = std::numeric_limits<quint64>::max() - 8;
constexpr quint64 SUM_OBJECT = std::numeric_limits<quint64>::max() - 9;
constexpr quint64 CHUNK_OBJECT = 256;
constexpr quint64 ROOT_FOLDER = 256;
constexpr quint64 ANY = std::numeric_limits<quint64>::max();

constexpr quint8 INODE_ITEM = 1;
constexpr quint8 REFERENCE_ITEM = 12;
constexpr quint8 NAME_ITEM = 84;
constexpr quint8 INDEX_ITEM = 96;
constexpr quint8 DATA_ITEM = 108;
constexpr quint8 SUM_ITEM = 128;
constexpr quint8 ROOT_ITEM = 132;
constexpr quint8 EXTENT_ITEM = 168;
constexpr quint8 NODE_ITEM = 169;
constexpr quint8 GROUP_ITEM = 192;
constexpr quint8 PLACE_ITEM = 204;
constexpr quint8 DEVICE_ITEM = 216;
constexpr quint8 CHUNK_ITEM = 228;
constexpr quint8 STATE_ITEM = 249;

constexpr quint8 KIND_FILE = 1;
constexpr quint8 KIND_FOLDER = 2;
constexpr quint8 KIND_LINK = 7;

struct NMethod
{
    QLatin1StringView name;
    NBlockMethod method;
    quint8 number;
    quint64 feature;
};

constexpr std::array METHODS{
    NMethod{ QLatin1StringView("none"), NBlockMethod::STORED, 0, 0 },
    NMethod{ QLatin1StringView("zstd"), NBlockMethod::ZSTD, 3, 0x10 },
    NMethod{ QLatin1StringView("lzo"), NBlockMethod::LZO, 2, 0x8 },
    NMethod{ QLatin1StringView("zlib"), NBlockMethod::ZLIB, 1, 0 },
};

[[nodiscard]] constexpr quint64 AlignUp(quint64 value, quint64 unit)
{
    return (value + unit - 1) / unit * unit;
}

[[nodiscard]] quint64 GetNumber(const NPackNode& node)
{
    return ROOT_FOLDER + node.index;
}

[[nodiscard]] bool IsInner(const NPackNode& node)
{
    return !node.IsDirectory() && (node.item->IsLink() || node.item->size <= MAX_INNER_SIZE);
}

[[nodiscard]] quint64 GetNameHash(const QByteArray& name)
{
    return ~NCrc32c::Update(1, reinterpret_cast<const quint8*>(name.constData()), static_cast<size_t>(name.size()));
}

void AddTime(NByteBuilder& out, quint64 time)
{
    out.AddLe(time);
    out.AddLe(quint32{ 0 });
}

}

NBtrfsBuilder::NBtrfsBuilder(const NPackJob& job, const NPackInput& input, NFileWriter& out)
    : input(input)
    , out(out)
    , tree(job.items)
    , level(job.level)
    , wantedSize(NDiskLayout::ReadSize(job.values.value(NDiskLayout::SIZE_SLOT)) / SECTOR_SIZE * SECTOR_SIZE)
    , time(static_cast<quint64>(QDateTime::currentSecsSinceEpoch()))
    , identity{ QUuid::createUuid().toRfc4122(), QUuid::createUuid().toRfc4122() }
    , deviceId(QUuid::createUuid().toRfc4122())
    , dataEnd(DATA_START)
{
    const auto found = std::ranges::find(METHODS, job.values.value(QStringLiteral("method")), &NMethod::name);
    const NMethod& chosen = found != METHODS.end() ? *found : METHODS.front();
    this->method = chosen.method;
    this->methodNumber = chosen.number;
    this->feature = chosen.feature;
}

QStringList NBtrfsBuilder::GetMethods()
{
    QStringList names;
    for(const NMethod& item : METHODS)
    {
        names.push_back(item.name);
    }
    return names;
}

void NBtrfsBuilder::Write()
{
    WriteData();
    MakeChunks(0);
    this->nodeStart = std::ranges::find(this->chunks, NODE_KIND, &NChunk::kind)->start;
    this->nodeEnd = this->nodeStart;
    WriteFiles();
    WriteSums();
    WriteEmptyFolder();
    MakePlan();
    const auto writeNode = [this](quint64 address, const std::vector<quint8>& data)
    {
        WriteAt(address, data);
    };
    WriteDevice(writeNode, [this](int nodeLevel)
                {
                    const quint64 address = FindPlace(this->nodeEnd, NODE_SIZE, this->nodeStart);
                    this->nodeEnd = address + NODE_SIZE;
                    this->nodes.push_back({ address, DEVICE_TREE, nodeLevel });
                    return address;
                });
    const NNode& last = this->plan.extentNodes.back();
    WriteMain({ last.address, last.level });
    std::vector<NNode> all = this->nodes;
    all.insert(all.end(), this->plan.extentNodes.begin(), this->plan.extentNodes.end());
    size_t next = 0;
    NBtrfsTree extentTree(EXTENT_TREE, this->identity, [this, &next](int)
                          {
                              return this->plan.extentNodes[next++].address;
                          },
                          writeNode);
    AddExtents(extentTree, all);
    const NRoot extentRoot = extentTree.Finish();
    Q_ASSERT(extentRoot.address == last.address);
    WriteUntil(this->diskSize);
    WriteChunks();
    WriteSuper();
}

quint64 NBtrfsBuilder::FindPlace(quint64 address, quint64 size, quint64 areaStart)
{
    bool isMoved = true;
    while(isMoved)
    {
        isMoved = false;
        const quint64 chunkEnd = areaStart + ((address - areaStart) / CHUNK_SIZE + 1) * CHUNK_SIZE;
        if(address + size > chunkEnd)
        {
            address = chunkEnd;
            isMoved = true;
        }
        for(const quint64 copy : SUPER_COPIES)
        {
            if(address < copy + SUPER_AREA && address + size > copy)
            {
                address = copy + SUPER_AREA;
                isMoved = true;
            }
        }
    }
    return address;
}

void NBtrfsBuilder::WriteUntil(quint64 address)
{
    static const std::vector<quint8> ZEROS(MEGABYTE);
    while(this->out.GetPos() < address)
    {
        this->out.Write(ZEROS.data(), static_cast<size_t>(std::min<quint64>(address - this->out.GetPos(), ZEROS.size())));
    }
}

void NBtrfsBuilder::WriteAt(quint64 address, std::span<const quint8> data)
{
    WriteUntil(address);
    this->out.Write(data);
}

std::vector<quint8> NBtrfsBuilder::Pack(std::span<const quint8> data) const
{
    std::vector<quint8> packed = this->method == NBlockMethod::LZO ? PackSectors(data) : NBlockCompressor::Pack(this->method, data, this->level);
    if(AlignUp(packed.size(), SECTOR_SIZE) >= AlignUp(data.size(), SECTOR_SIZE))
    {
        packed.clear();
    }
    return packed;
}

// With LZO, each sector is packed alone. Its size is never cut by the end of a packed sector.
std::vector<quint8> NBtrfsBuilder::PackSectors(std::span<const quint8> data) const
{
    NByteBuilder out;
    out.AddLe(quint32{ 0 });
    for(size_t start = 0; start < data.size(); start += SECTOR_SIZE)
    {
        const std::vector<quint8> packed = NBlockCompressor::Pack(NBlockMethod::LZO, data.subspan(start, std::min<size_t>(SECTOR_SIZE, data.size() - start)), this->level);
        if(SECTOR_SIZE - out.GetBytes().size() % SECTOR_SIZE < sizeof(quint32))
        {
            out.Pad(SECTOR_SIZE);
        }
        out.AddLe(static_cast<quint32>(packed.size()));
        out.AddBytes(packed);
    }
    std::vector<quint8> bytes = out.GetBytes();
    qToLittleEndian(static_cast<quint32>(bytes.size()), bytes.data());
    return bytes;
}

void NBtrfsBuilder::WriteData()
{
    const NPackMonitor& monitor = this->input.GetMonitor();
    NOrderedPool pool(std::max(1U, std::thread::hardware_concurrency()));
    for(const std::unique_ptr<NPackNode>& node : this->tree.GetNodes())
    {
        if(node->IsDirectory() || IsInner(*node))
        {
            continue;
        }
        const NSourcePtr source = this->input.Open(*node->item);
        NChunkPacker::Add(*source, PIECE_SIZE, &monitor, [this](std::span<const quint8> data)
                          {
                              std::vector<quint8> packed = Pack(data);
                              return packed;
                          },
                          [this, number = GetNumber(*node)](std::span<const quint8> data, const std::vector<quint8>& packed)
                          {
                              AddPiece(number, data, packed);
                          },
                          pool);
    }
    pool.Finish();
}

void NBtrfsBuilder::AddPiece(quint64 inode, std::span<const quint8> data, const std::vector<quint8>& packed)
{
    const bool isPacked = !packed.empty();
    std::vector<quint8> bytes = isPacked ? packed : std::vector<quint8>(data.begin(), data.end());
    bytes.resize(static_cast<size_t>(AlignUp(bytes.size(), SECTOR_SIZE)));
    const quint64 address = FindPlace(this->dataEnd, bytes.size(), DATA_START);
    if(this->sumRanges.empty() || address != this->dataEnd)
    {
        this->sumRanges.push_back({ address, this->sums.size() });
    }
    WriteAt(address, bytes);
    this->dataEnd = address + bytes.size();
    for(size_t start = 0; start < bytes.size(); start += SECTOR_SIZE)
    {
        this->sums.push_back(NCrc32c::Update(0, bytes.data() + start, SECTOR_SIZE));
    }
    NExtent* const last = !this->extents.empty() && this->extents.back().inode == inode ? &this->extents.back() : nullptr;
    const quint64 offset = last ? last->offset + last->size : 0;
    const quint64 size = AlignUp(data.size(), SECTOR_SIZE);
    const bool isNewChunk = (address - DATA_START) % CHUNK_SIZE == 0;
    if(last && !isPacked && !last->isPacked && last->address + last->diskSize == address && !isNewChunk && last->size + size <= MAX_EXTENT)
    {
        last->size += size;
        last->diskSize += size;
        return;
    }
    this->extents.push_back({ inode, offset, size, address, bytes.size(), isPacked });
}

NBtrfsTree NBtrfsBuilder::StartTree(quint64 owner)
{
    return NBtrfsTree(owner, this->identity, [this, owner](int nodeLevel)
                      {
                          const quint64 address = FindPlace(this->nodeEnd, NODE_SIZE, this->nodeStart);
                          this->nodeEnd = address + NODE_SIZE;
                          this->nodes.push_back({ address, owner, nodeLevel });
                          return address;
                      },
                      [this](quint64 address, const std::vector<quint8>& data)
                      {
                          WriteAt(address, data);
                      });
}

QByteArray NBtrfsBuilder::MakeInode(quint64 size, quint64 bytes, quint32 links, quint32 mode, quint64 time)
{
    constexpr size_t RESERVED_SIZE = 32;
    NByteBuilder out;
    out.AddLe(GENERATION);
    out.AddLe(GENERATION);
    out.AddLe(size);
    out.AddLe(bytes);
    out.AddLe(quint64{ 0 });
    out.AddLe(links);
    out.AddLe(quint64{ 0 }); // owner and group
    out.AddLe(mode);
    out.AddLe(quint64{ 0 }); // device
    out.AddLe(quint64{ 0 }); // flags
    out.AddLe(quint64{ 0 });
    out.AddBytes(std::vector<quint8>(RESERVED_SIZE));
    for(int field = 0; field < 4; field++) // read, changed here, changed, made
    {
        AddTime(out, time);
    }
    return QByteArray(out.GetBytes());
}

QByteArray NBtrfsBuilder::MakeReference(quint64 index, const QByteArray& name)
{
    NByteBuilder out;
    out.AddLe(index);
    out.AddLe(static_cast<quint16>(name.size()));
    out.AddBytes(name);
    return QByteArray(out.GetBytes());
}

QByteArray NBtrfsBuilder::MakeName(const NKey& place, quint8 kind, const QByteArray& name)
{
    NByteBuilder out;
    NBtrfsTree::AddKey(out, place);
    out.AddLe(GENERATION);
    out.AddLe(quint16{ 0 });
    out.AddLe(static_cast<quint16>(name.size()));
    out.AddU8(kind);
    out.AddBytes(name);
    return QByteArray(out.GetBytes());
}

// The files in the order of their numbers, and each with everything that belongs to it
void NBtrfsBuilder::WriteFiles()
{
    NBtrfsTree files = StartTree(FILE_TREE);
    std::vector<quint64> indexes(this->tree.GetNodes().size()); // in the folder
    auto extent = this->extents.cbegin();
    for(const std::unique_ptr<NPackNode>& node : this->tree.GetNodes())
    {
        constexpr quint64 FIRST_INDEX = 2;
        quint64 next = FIRST_INDEX;
        for(const NPackNode* child : node->children)
        {
            indexes[child->index] = next++;
        }
        if(node->IsDirectory())
        {
            AddFolder(files, *node, indexes[node->index]);
        }
        else
        {
            const quint64 number = GetNumber(*node);
            const quint64 size = NUnixNode::GetDataSize(*node);
            files.Add({ number, INODE_ITEM, 0 }, MakeInode(size, IsInner(*node) ? size : AlignUp(size, SECTOR_SIZE), 1, NUnixNode::GetMode(*node), static_cast<quint64>(NUnixNode::GetTime(*node))));
            files.Add({ number, REFERENCE_ITEM, GetNumber(*node->parent) }, MakeReference(indexes[node->index], NUnixNode::GetName(*node)));
            AddFile(files, *node, extent);
        }
    }
    this->fileRoot = files.Finish();
}

void NBtrfsBuilder::AddFolder(NBtrfsTree& out, const NPackNode& node, quint64 parentIndex)
{
    constexpr qsizetype MAX_ITEM = 4000;
    const quint64 number = GetNumber(node);
    std::map<quint64, QByteArray> byHash; // names with the same hash share an item
    std::vector<QByteArray> byIndex;
    quint64 size = 0;
    for(const NPackNode* child : node.children)
    {
        const QByteArray name = NUnixNode::GetName(*child);
        const quint8 kind = child->IsDirectory() ? KIND_FOLDER : child->item->IsLink() ? KIND_LINK
                                                                                       : KIND_FILE;
        const QByteArray item = MakeName({ GetNumber(*child), INODE_ITEM, 0 }, kind, name);
        QByteArray& shared = byHash[GetNameHash(name)];
        shared += item;
        if(shared.size() > MAX_ITEM)
        {
            ThrowUnsupported(child->item->path);
        }
        byIndex.push_back(item);
        size += static_cast<quint64>(name.size()) * 2; // it is stored in two ways
    }
    out.Add({ number, INODE_ITEM, 0 }, MakeInode(size, 0, 1, NUnixNode::GetMode(node), static_cast<quint64>(NUnixNode::GetTime(node))));
    out.Add({ number, REFERENCE_ITEM, node.parent ? GetNumber(*node.parent) : number }, node.parent ? MakeReference(parentIndex, NUnixNode::GetName(node)) : MakeReference(0, QByteArrayLiteral("..")));
    for(const auto& [hash, item] : byHash)
    {
        out.Add({ number, NAME_ITEM, hash }, item);
    }
    quint64 index = 2;
    for(const QByteArray& item : byIndex)
    {
        out.Add({ number, INDEX_ITEM, index++ }, item);
    }
}

void NBtrfsBuilder::AddFile(NBtrfsTree& out, const NPackNode& node, std::vector<NExtent>::const_iterator& extent)
{
    constexpr quint8 IS_INNER = 0;
    constexpr quint8 IS_ON_DISK = 1;
    const quint64 number = GetNumber(node);
    const auto start = [](quint64 size, quint8 method, quint8 kind)
    {
        NByteBuilder item;
        item.AddLe(GENERATION);
        item.AddLe(size);
        item.AddU8(method);
        item.AddU8(0); // not encrypted
        item.AddLe(quint16{ 0 });
        item.AddU8(kind);
        return item;
    };
    if(IsInner(node))
    {
        QByteArray data = node.item->IsLink() ? node.item->linkTarget.toUtf8() : QByteArray(static_cast<qsizetype>(node.item->size), Qt::Uninitialized);
        if(!node.item->IsLink() && !data.isEmpty())
        {
            this->input.Open(*node.item)->ReadExact(reinterpret_cast<quint8*>(data.data()), static_cast<size_t>(data.size()));
            this->input.GetMonitor().Advance(static_cast<quint64>(data.size()));
        }
        if(!data.isEmpty())
        {
            constexpr qsizetype MAX_TARGET = 4000;
            if(data.size() > MAX_TARGET)
            {
                ThrowUnsupported(node.item->path);
            }
            NByteBuilder item = start(static_cast<quint64>(data.size()), 0, IS_INNER);
            item.AddBytes(data);
            out.Add({ number, DATA_ITEM, 0 }, QByteArray(item.GetBytes()));
        }
        return;
    }
    for(; extent != this->extents.cend() && extent->inode == number; ++extent)
    {
        NByteBuilder item = start(extent->size, extent->isPacked ? this->methodNumber : 0, IS_ON_DISK);
        item.AddLe(extent->address);
        item.AddLe(extent->diskSize);
        item.AddLe(quint64{ 0 });
        item.AddLe(extent->size);
        out.Add({ number, DATA_ITEM, extent->offset }, QByteArray(item.GetBytes()));
    }
}

void NBtrfsBuilder::WriteSums()
{
    constexpr size_t MAX_COUNT = 3072; // in an item
    NBtrfsTree list = StartTree(SUM_TREE);
    for(size_t range = 0; range < this->sumRanges.size(); range++)
    {
        const size_t end = range + 1 < this->sumRanges.size() ? this->sumRanges[range + 1].first : this->sums.size();
        for(size_t first = this->sumRanges[range].first; first < end; first += MAX_COUNT)
        {
            NByteBuilder item;
            for(const quint32 sum : std::span(this->sums).subspan(first, std::min(MAX_COUNT, end - first)))
            {
                item.AddLe(sum);
            }
            list.Add({ SUM_OBJECT, SUM_ITEM, this->sumRanges[range].address + (first - this->sumRanges[range].first) * SECTOR_SIZE }, QByteArray(item.GetBytes()));
        }
    }
    this->sumRoot = list.Finish();
}

// Where the file system keeps data while it is moved
void NBtrfsBuilder::WriteEmptyFolder()
{
    constexpr quint32 MODE_FOLDER = 040755;
    NBtrfsTree folder = StartTree(MOVE_TREE);
    folder.Add({ ROOT_FOLDER, INODE_ITEM, 0 }, MakeInode(0, 0, 1, MODE_FOLDER, this->time));
    folder.Add({ ROOT_FOLDER, REFERENCE_ITEM, ROOT_FOLDER }, MakeReference(0, QByteArrayLiteral("..")));
    this->emptyRoot = folder.Finish();
}

// end: behind the last node. 0 if it is not known yet
void NBtrfsBuilder::MakeChunks(quint64 end)
{
    constexpr quint64 MIN_DATA = 8 * MEGABYTE;
    constexpr quint64 MIN_FREE = 24 * MEGABYTE; // for new nodes
    constexpr quint64 FREE_SHARE = 4;
    this->chunks = { { SYSTEM_START, SYSTEM_SIZE, SYSTEM_KIND } };
    const auto add = [this](quint64 start, quint64 size, quint64 kind)
    {
        while(size > 0)
        {
            const quint64 part = std::min(size, CHUNK_SIZE);
            this->chunks.push_back({ start, part, kind });
            start += part;
            size -= part;
        }
        return start;
    };
    const quint64 start = add(DATA_START, std::max(AlignUp(this->dataEnd - DATA_START, MEGABYTE), MIN_DATA), DATA_KIND);
    const quint64 used = end > start ? end - start : 0;
    const quint64 chunksEnd = add(start, AlignUp(used + std::max(used / FREE_SHARE, MIN_FREE), MEGABYTE), NODE_KIND);
    this->diskSize = std::max(chunksEnd, this->wantedSize);
}

std::vector<NBtrfsBuilder::NNode> NBtrfsBuilder::CountExtentNodes(const std::vector<NNode>& all, quint64& address) const
{
    std::vector<NNode> found;
    NBtrfsTree list(EXTENT_TREE, this->identity, [this, &found, &address](int nodeLevel)
                    {
                        const quint64 place = FindPlace(address, NODE_SIZE, this->nodeStart);
                        address = place + NODE_SIZE;
                        found.push_back({ place, EXTENT_TREE, nodeLevel });
                        return place;
                    },
                    nullptr);
    AddExtents(list, all);
    const NRoot root = list.Finish();
    Q_ASSERT(root.address == found.back().address);
    return found;
}

// The last trees describe also their own nodes, so their size is found step by step.
void NBtrfsBuilder::MakePlan()
{
    this->plan.extentNodes.assign(1, {});
    size_t deviceNodes = 0;
    size_t extentNodes = 0;
    while(deviceNodes != this->plan.deviceNodes || extentNodes != this->plan.extentNodes.size())
    {
        deviceNodes = this->plan.deviceNodes;
        extentNodes = this->plan.extentNodes.size();
        std::vector<NNode> all = this->nodes;
        quint64 address = this->nodeEnd;
        const auto add = [this, &all, &address](quint64 owner)
        {
            const quint64 place = FindPlace(address, NODE_SIZE, this->nodeStart);
            address = place + NODE_SIZE;
            all.push_back({ place, owner, 0 });
        };
        for(size_t index = 0; index < deviceNodes; index++)
        {
            add(DEVICE_TREE);
        }
        add(MAIN_TREE);
        quint64 extentStart = address;
        for(size_t index = 0; index < extentNodes; index++)
        {
            add(EXTENT_TREE);
        }
        MakeChunks(address);
        size_t count = 0;
        WriteDevice(nullptr, [&count](int)
                    {
                        count++;
                        return quint64{ 0 };
                    });
        this->plan.deviceNodes = count;
        WriteChunks();
        this->plan.extentNodes = CountExtentNodes(all, extentStart);
    }
    // How much of each area is in use
    std::vector<std::pair<quint64, quint64>> used;
    for(const NExtent& extent : this->extents)
    {
        used.emplace_back(extent.address, extent.diskSize);
    }
    quint64 address = this->nodeEnd;
    const size_t lastNodes = this->plan.deviceNodes + 1 + this->plan.extentNodes.size();
    for(const NNode& node : this->nodes)
    {
        used.emplace_back(node.address, NODE_SIZE);
    }
    for(size_t index = 0; index < lastNodes; index++)
    {
        const quint64 place = FindPlace(address, NODE_SIZE, this->nodeStart);
        address = place + NODE_SIZE;
        used.emplace_back(place, NODE_SIZE);
    }
    this->chunks.front().used = this->chunkNodes.size() * NODE_SIZE;
    auto chunk = this->chunks.begin();
    for(const auto& [start, size] : used)
    {
        while(start >= chunk->start + chunk->size)
        {
            ++chunk;
        }
        chunk->used += size;
    }
}

void NBtrfsBuilder::WriteDevice(const NBtrfsTree::NUse& use, const NBtrfsTree::NAllocate& allocate)
{
    constexpr qsizetype STATE_SIZE = 40;
    NBtrfsTree list(DEVICE_TREE, this->identity, allocate, use);
    list.Add({ 0, STATE_ITEM, 1 }, QByteArray(STATE_SIZE, '\0'));
    for(const NChunk& chunk : this->chunks)
    {
        NByteBuilder item;
        item.AddLe(CHUNK_TREE);
        item.AddLe(CHUNK_OBJECT);
        item.AddLe(chunk.start);
        item.AddLe(chunk.size);
        item.AddBytes(this->identity.chunks);
        list.Add({ 1, PLACE_ITEM, chunk.start }, QByteArray(item.GetBytes()));
    }
    this->deviceRoot = list.Finish();
}

void NBtrfsBuilder::AddExtents(NBtrfsTree& list, const std::vector<NNode>& all) const
{
    constexpr quint8 DATA_OWNER = 178;
    constexpr quint8 NODE_OWNER = 176;
    constexpr quint64 IS_DATA = 1;
    constexpr quint64 IS_NODE = 2;
    const auto start = [](quint64 kind)
    {
        NByteBuilder item;
        item.AddLe(quint64{ 1 }); // references
        item.AddLe(GENERATION);
        item.AddLe(kind);
        return item;
    };
    const auto addNode = [&](const NNode& node)
    {
        NByteBuilder item = start(IS_NODE);
        item.AddU8(NODE_OWNER);
        item.AddLe(node.owner);
        list.Add({ node.address, NODE_ITEM, static_cast<quint64>(node.level) }, QByteArray(item.GetBytes()));
    };
    auto extent = this->extents.cbegin();
    auto node = all.cbegin();
    auto chunkNode = this->chunkNodes.cbegin();
    for(const NChunk& chunk : this->chunks)
    {
        const quint64 end = chunk.start + chunk.size;
        bool hasGroup = false;
        const auto addGroup = [&](quint64 address)
        {
            if(!hasGroup && address > chunk.start)
            {
                NByteBuilder item;
                item.AddLe(chunk.used);
                item.AddLe(CHUNK_OBJECT);
                item.AddLe(chunk.kind);
                list.Add({ chunk.start, GROUP_ITEM, chunk.size }, QByteArray(item.GetBytes()));
                hasGroup = true;
            }
        };
        for(; chunkNode != this->chunkNodes.cend() && chunkNode->address < end; ++chunkNode)
        {
            addGroup(chunkNode->address);
            addNode(*chunkNode);
        }
        for(; extent != this->extents.cend() && extent->address < end; ++extent)
        {
            addGroup(extent->address);
            NByteBuilder item = start(IS_DATA);
            item.AddU8(DATA_OWNER);
            item.AddLe(FILE_TREE);
            item.AddLe(extent->inode);
            item.AddLe(extent->offset);
            item.AddLe(quint32{ 1 });
            list.Add({ extent->address, EXTENT_ITEM, extent->diskSize }, QByteArray(item.GetBytes()));
        }
        for(; node != all.cend() && node->address < end; ++node)
        {
            addGroup(node->address);
            addNode(*node);
        }
        addGroup(ANY);
    }
}

QByteArray NBtrfsBuilder::MakeRoot(const NRoot& root, quint64 folder, quint64 time)
{
    constexpr quint32 MODE_FOLDER = 040755;
    constexpr quint64 INODE_SIZE = 3;
    constexpr size_t KEY_SIZE = 17;
    constexpr size_t ID_COUNT = 3;
    constexpr size_t ID_SIZE = 16;
    constexpr size_t RESERVED_SIZE = 64;
    const bool isVolume = folder != 0;
    NByteBuilder out;
    out.AddBytes(MakeInode(INODE_SIZE, NODE_SIZE, 1, MODE_FOLDER, 0));
    out.AddLe(GENERATION);
    out.AddLe(folder);
    out.AddLe(root.address);
    out.AddLe(quint64{ 0 });
    out.AddLe(NODE_SIZE);
    out.AddLe(quint64{ 0 });
    out.AddLe(quint64{ 0 });
    out.AddLe(quint32{ 1 });
    out.AddBytes(std::vector<quint8>(KEY_SIZE + 1));
    out.AddU8(static_cast<quint8>(root.level));
    out.AddLe(GENERATION);
    out.AddBytes(isVolume ? QUuid::createUuid().toRfc4122() : QByteArray(ID_SIZE, '\0'));
    out.AddBytes(std::vector<quint8>((ID_COUNT - 1) * ID_SIZE + 4 * sizeof(quint64)));
    AddTime(out, isVolume ? time : 0);
    AddTime(out, isVolume ? time : 0);
    AddTime(out, 0);
    AddTime(out, 0);
    out.AddBytes(std::vector<quint8>(RESERVED_SIZE));
    return QByteArray(out.GetBytes());
}

// The list of the other trees
void NBtrfsBuilder::WriteMain(const NRoot& extentRoot)
{
    constexpr quint32 MODE_FOLDER = 040755;
    const QByteArray name = QByteArrayLiteral("default");
    NBtrfsTree list = StartTree(MAIN_TREE);
    list.Add({ EXTENT_TREE, ROOT_ITEM, 0 }, MakeRoot(extentRoot, 0, 0));
    list.Add({ DEVICE_TREE, ROOT_ITEM, 0 }, MakeRoot(this->deviceRoot, 0, 0));
    list.Add({ FILE_TREE, REFERENCE_ITEM, MAIN_FOLDER }, MakeReference(0, name));
    list.Add({ FILE_TREE, ROOT_ITEM, 0 }, MakeRoot(this->fileRoot, ROOT_FOLDER, this->time));
    list.Add({ MAIN_FOLDER, INODE_ITEM, 0 }, MakeInode(0, NODE_SIZE, 1, MODE_FOLDER, this->time));
    list.Add({ MAIN_FOLDER, REFERENCE_ITEM, MAIN_FOLDER }, MakeReference(0, QByteArrayLiteral("..")));
    list.Add({ MAIN_FOLDER, NAME_ITEM, GetNameHash(name) }, MakeName({ FILE_TREE, ROOT_ITEM, ANY }, KIND_FOLDER, name));
    list.Add({ SUM_TREE, ROOT_ITEM, 0 }, MakeRoot(this->sumRoot, 0, 0));
    list.Add({ MOVE_TREE, ROOT_ITEM, 0 }, MakeRoot(this->emptyRoot, ROOT_FOLDER, this->time));
    this->mainRoot = list.Finish();
}

QByteArray NBtrfsBuilder::MakeChunk(const NChunk& chunk) const
{
    constexpr quint64 STRIPE_SIZE = 65536;
    const bool isSystem = chunk.kind == SYSTEM_KIND;
    const quint32 unit = static_cast<quint32>(isSystem ? SECTOR_SIZE : STRIPE_SIZE);
    NByteBuilder out;
    out.AddLe(chunk.size);
    out.AddLe(EXTENT_TREE);
    out.AddLe(STRIPE_SIZE);
    out.AddLe(chunk.kind);
    out.AddLe(unit);
    out.AddLe(unit);
    out.AddLe(static_cast<quint32>(SECTOR_SIZE));
    out.AddLe(quint16{ 1 }); // copies
    out.AddLe(static_cast<quint16>(isSystem ? 0 : 1));
    out.AddLe(quint64{ 1 }); // the disk
    out.AddLe(chunk.start);
    out.AddBytes(this->deviceId);
    return QByteArray(out.GetBytes());
}

QByteArray NBtrfsBuilder::MakeDevice() const
{
    quint64 used = 0;
    for(const NChunk& chunk : this->chunks)
    {
        used += chunk.size;
    }
    NByteBuilder out;
    out.AddLe(quint64{ 1 });
    out.AddLe(this->diskSize);
    out.AddLe(used);
    for(int field = 0; field < 3; field++) // the units for reading and writing
    {
        out.AddLe(static_cast<quint32>(SECTOR_SIZE));
    }
    out.AddBytes(std::vector<quint8>(3 * sizeof(quint64) + sizeof(quint32) + 2));
    out.AddBytes(this->deviceId);
    out.AddBytes(this->identity.volume);
    return QByteArray(out.GetBytes());
}

// Counts the nodes too, which the other trees need to know before everything is written.
void NBtrfsBuilder::WriteChunks()
{
    const bool isReady = this->out.GetPos() == this->diskSize;
    this->chunkNodes.clear();
    NBtrfsTree list(CHUNK_TREE, this->identity, [this](int nodeLevel)
                    {
                        const quint64 address = SYSTEM_START + this->chunkNodes.size() * NODE_SIZE;
                        this->chunkNodes.push_back({ address, CHUNK_TREE, nodeLevel });
                        return address;
                    },
                    [this, isReady](quint64 address, const std::vector<quint8>& data)
                    {
                        if(isReady)
                        {
                            this->out.WriteAt(address, data);
                        }
                    });
    list.Add({ 1, DEVICE_ITEM, 1 }, MakeDevice());
    for(const NChunk& chunk : this->chunks)
    {
        list.Add({ CHUNK_OBJECT, CHUNK_ITEM, chunk.start }, MakeChunk(chunk));
    }
    this->chunkRoot = list.Finish();
    if(this->chunkNodes.size() * NODE_SIZE > SYSTEM_SIZE / 2)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
}

void NBtrfsBuilder::WriteSuper()
{
    constexpr size_t SUPER_SIZE = 4096;
    constexpr size_t SUM_SIZE = 32;
    constexpr size_t NAME_SIZE = 256;
    constexpr size_t CHUNKS_PLACE = 811;
    constexpr quint64 WAS_WRITTEN = 1;
    constexpr quint64 FEATURES = 0x1 | 0x20 | 0x40 | 0x100; // back references, large nodes, and short items for them
    constexpr quint32 KEY_SIZE = 17;
    quint64 used = 0;
    for(const NChunk& chunk : this->chunks)
    {
        used += chunk.used;
    }
    const QByteArray systemChunk = MakeChunk(this->chunks.front());
    const auto write = [&](quint64 offset)
    {
        NByteBuilder out;
        out.AddBytes(std::vector<quint8>(SUM_SIZE));
        out.AddBytes(this->identity.volume);
        out.AddLe(offset);
        out.AddLe(WAS_WRITTEN);
        out.AddBytes(QByteArrayLiteral("_BHRfS_M"));
        out.AddLe(GENERATION);
        out.AddLe(this->mainRoot.address);
        out.AddLe(this->chunkRoot.address);
        out.AddLe(quint64{ 0 }); // no log
        out.AddLe(quint64{ 0 });
        out.AddLe(this->diskSize);
        out.AddLe(used);
        out.AddLe(MAIN_FOLDER);
        out.AddLe(quint64{ 1 }); // disks
        out.AddLe(static_cast<quint32>(SECTOR_SIZE));
        out.AddLe(static_cast<quint32>(NODE_SIZE));
        out.AddLe(static_cast<quint32>(NODE_SIZE));
        out.AddLe(static_cast<quint32>(SECTOR_SIZE));
        out.AddLe(KEY_SIZE + static_cast<quint32>(systemChunk.size()));
        out.AddLe(GENERATION);
        out.AddLe(quint64{ 0 });
        out.AddLe(quint64{ 0 });
        out.AddLe(FEATURES | this->feature);
        out.AddLe(quint16{ 0 }); // CRC-32C
        out.AddU8(static_cast<quint8>(this->mainRoot.level));
        out.AddU8(static_cast<quint8>(this->chunkRoot.level));
        out.AddU8(0);
        out.AddBytes(MakeDevice());
        out.AddBytes(std::vector<quint8>(NAME_SIZE));
        out.AddLe(ANY); // there is no list of free space
        out.AddBytes(std::vector<quint8>(CHUNKS_PLACE - out.GetBytes().size()));
        NBtrfsTree::AddKey(out, { CHUNK_OBJECT, CHUNK_ITEM, SYSTEM_START });
        out.AddBytes(systemChunk);
        std::vector<quint8> super = out.GetBytes();
        super.resize(SUPER_SIZE);
        qToLittleEndian(NCrc32c::Update(0, super.data() + SUM_SIZE, super.size() - SUM_SIZE), super.data());
        this->out.WriteAt(offset, super);
    };
    write(SUPER_OFFSET);
    for(const quint64 copy : SUPER_COPIES)
    {
        if(copy + SUPER_SIZE <= this->diskSize)
        {
            write(copy);
        }
    }
}

}
