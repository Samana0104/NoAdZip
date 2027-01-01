#include "NErofsBuilder.h"

#include <QUuid>

#include "NArchiveError.h"
#include "NBlockCompressor.h"
#include "NByteBuilder.h"
#include "NChunkPacker.h"
#include "NCrc32c.h"
#include "NTimeEncoder.h"
#include "NUnixNode.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 SUPER_OFFSET = 1024;
constexpr quint64 INODE_SIZE = 64;
constexpr unsigned NUMBER_SHIFT = 5; // an inode is found by its place in units of 32 bytes
constexpr quint64 MAP_HEADER_SIZE = 16;
constexpr quint64 INDEX_ITEM_SIZE = 8;
constexpr quint16 STORED_TYPE = 0;
constexpr quint16 PACKED_TYPE = 1;
constexpr quint16 FOLLOWING_TYPE = 2;

struct NMethod
{
    QLatin1String name;
    NBlockMethod method;
    size_t pieceSize;
    quint8 number; // in the image
};

constexpr std::array METHODS{
    NMethod{ QLatin1String("lz4"), NBlockMethod::LZ4, 64 * 1024, 0 },
    NMethod{ QLatin1String("lzma"), NBlockMethod::LZMA_MICRO, 128 * 1024, 1 },
    NMethod{ QLatin1String("zstd"), NBlockMethod::ZSTD, 128 * 1024, 3 },
    NMethod{ QLatin1String("none"), NBlockMethod::STORED, 64 * 1024, 0 },
};

[[nodiscard]] constexpr quint64 AlignUp(quint64 value, quint64 unit)
{
    return (value + unit - 1) / unit * unit;
}

[[nodiscard]] const NMethod& FindMethod(NBlockMethod method)
{
    return *std::ranges::find(METHODS, method, &NMethod::method);
}

}

NErofsBuilder::NErofsBuilder(const NPackJob& job, const NPackInput& input, NFileWriter& out)
    : input(input)
    , out(out)
    , tree(job.items)
    , level(job.level)
    , inodes(tree.GetNodes().size())
{
    const auto found = std::ranges::find(METHODS, job.values.value(METHOD_SLOT), &NMethod::name);
    const NMethod& chosen = found != METHODS.end() ? *found : METHODS.front();
    this->method = chosen.method;
    this->pieceSize = chosen.pieceSize;
}

QStringList NErofsBuilder::GetMethods()
{
    QStringList names;
    for(const NMethod& item : METHODS)
    {
        names.push_back(item.name);
    }
    return names;
}

void NErofsBuilder::Write()
{
    PlaceInodes();
    WriteFolders();
    WriteFiles();
    WriteSuper();
}

quint64 NErofsBuilder::GetNumber(const NPackNode& node) const
{
    return this->inodes[node.index].offset >> NUMBER_SHIFT;
}

quint32 NErofsBuilder::GetNextBlock() const
{
    const quint64 block = this->out.GetPos() / BLOCK_SIZE;
    if(block >= std::numeric_limits<quint32>::max())
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    return static_cast<quint32>(block);
}

// The sizes are enough to find places for all inodes. They come before the data.
void NErofsBuilder::PlaceInodes()
{
    constexpr quint64 MAX_TAIL = BLOCK_SIZE - INODE_SIZE;
    quint64 position = BLOCK_SIZE;
    for(const std::unique_ptr<NPackNode>& node : this->tree.GetNodes())
    {
        NInode& inode = this->inodes[node->index];
        if(node->IsDirectory())
        {
            inode.size = static_cast<quint64>(MakeFolder(*node).size());
        }
        else
        {
            inode.size = NUnixNode::GetDataSize(*node);
            inode.isPacked = this->method != NBlockMethod::STORED && !node->item->IsLink() && inode.size > MAX_TAIL;
        }
        quint64 extra = 0;
        if(inode.isPacked)
        {
            extra = MAP_HEADER_SIZE + AlignUp(inode.size, BLOCK_SIZE) / BLOCK_SIZE * INDEX_ITEM_SIZE;
        }
        else
        {
            const quint64 tail = inode.size % BLOCK_SIZE;
            inode.tailSize = tail <= MAX_TAIL ? tail : 0;
            extra = inode.tailSize;
            // The inode and the end of its data share a block.
            if(position % BLOCK_SIZE + INODE_SIZE + extra > BLOCK_SIZE)
            {
                position = AlignUp(position, BLOCK_SIZE);
            }
        }
        inode.offset = position;
        position = AlignUp(position + INODE_SIZE + extra, INODE_SIZE);
    }
    WriteZeros(AlignUp(position, BLOCK_SIZE));
}

// Each block has the numbers of some files, and then their names.
QByteArray NErofsBuilder::MakeFolder(const NPackNode& node) const
{
    constexpr quint64 ITEM_SIZE = 12;
    constexpr quint8 KIND_FILE = 1;
    constexpr quint8 KIND_FOLDER = 2;
    constexpr quint8 KIND_LINK = 7;
    struct NItem
    {
        QByteArray name;
        const NPackNode* node;
    };
    std::vector<NItem> items{ { QByteArrayLiteral("."), &node }, { QByteArrayLiteral(".."), node.parent ? node.parent : &node } };
    for(const NPackNode* child : node.children)
    {
        items.push_back({ NUnixNode::GetName(*child), child });
    }
    std::ranges::sort(items, {}, &NItem::name);
    QByteArray folder;
    size_t index = 0;
    while(index < items.size())
    {
        quint64 size = 0;
        size_t end = index;
        while(end < items.size() && size + ITEM_SIZE + static_cast<quint64>(items[end].name.size()) <= BLOCK_SIZE)
        {
            size += ITEM_SIZE + static_cast<quint64>(items[end].name.size());
            end++;
        }
        NByteBuilder block;
        QByteArray names;
        for(size_t item = index; item < end; item++)
        {
            const NPackNode& target = *items[item].node;
            block.AddLe(GetNumber(target));
            block.AddLe(static_cast<quint16>((end - index) * ITEM_SIZE + static_cast<quint64>(names.size())));
            block.AddU8(target.IsDirectory() ? KIND_FOLDER : target.item->IsLink() ? KIND_LINK
                                                                                   : KIND_FILE);
            block.AddU8(0);
            names += items[item].name;
        }
        block.AddBytes(names);
        if(end < items.size())
        {
            block.Pad(BLOCK_SIZE);
        }
        folder += QByteArray(block.GetBytes());
        index = end;
    }
    return folder;
}

void NErofsBuilder::WriteFolders()
{
    for(const std::unique_ptr<NPackNode>& node : this->tree.GetNodes())
    {
        if(!node->IsDirectory() && !node->item->IsLink())
        {
            continue;
        }
        NInode& inode = this->inodes[node->index];
        const QByteArray data = node->IsDirectory() ? MakeFolder(*node) : node->item->linkTarget.toUtf8();
        const qsizetype rest = data.size() - static_cast<qsizetype>(inode.tailSize);
        if(rest > 0)
        {
            inode.start = GetNextBlock();
            this->out.Write(data.first(rest));
            WriteZeros(AlignUp(this->out.GetPos(), BLOCK_SIZE) - this->out.GetPos());
        }
        WriteInode(*node, data.sliced(rest));
    }
}

void NErofsBuilder::WriteFiles()
{
    const NPackMonitor& monitor = this->input.GetMonitor();
    const size_t pieceBlocks = this->pieceSize / BLOCK_SIZE;
    const NChunkPacker::NPack pack = [this](std::span<const quint8> data)
    {
        std::vector<quint8> packed = NBlockCompressor::Pack(this->method, data, this->level);
        if(AlignUp(packed.size(), BLOCK_SIZE) >= AlignUp(data.size(), BLOCK_SIZE))
        {
            packed.clear();
        }
        return packed;
    };
    NOrderedPool pool(std::max(1U, std::thread::hardware_concurrency()));
    for(const std::unique_ptr<NPackNode>& node : this->tree.GetNodes())
    {
        if(node->IsDirectory() || node->item->IsLink())
        {
            continue;
        }
        NInode& inode = this->inodes[node->index];
        const NSourcePtr source = this->input.Open(*node->item);
        if(inode.isPacked)
        {
            const auto state = std::make_shared<NFileState>();
            pool.AddStep([this, state]
                         {
                             state->start = GetNextBlock();
                         });
            NChunkPacker::Add(*source, pieceBlocks * BLOCK_SIZE, &monitor, pack, [this, state](std::span<const quint8> data, const std::vector<quint8>& packed)
                              {
                                  AddPiece(*state, data, packed);
                              },
                              pool);
            pool.AddStep([this, state, &inode, item = node.get()]
                         {
                             // Without any packed piece, the data is there as it is.
                             inode.isPacked = state->hasPacked;
                             inode.start = inode.isPacked ? state->blocks : state->start;
                             WriteInode(*item, inode.isPacked ? QByteArray(state->index) : QByteArray());
                         });
            continue;
        }
        pool.Finish();
        inode.start = inode.size > inode.tailSize ? GetNextBlock() : 0;
        quint64 left = inode.size - inode.tailSize;
        std::vector<quint8> buffer(static_cast<size_t>(std::min<quint64>(inode.size, this->pieceSize)));
        while(left > 0)
        {
            const size_t size = static_cast<size_t>(std::min<quint64>(left, buffer.size()));
            source->ReadExact(buffer.data(), size);
            this->out.Write(buffer.data(), size);
            monitor.Advance(size);
            left -= size;
        }
        WriteZeros(AlignUp(this->out.GetPos(), BLOCK_SIZE) - this->out.GetPos());
        QByteArray tail(static_cast<qsizetype>(inode.tailSize), Qt::Uninitialized);
        source->ReadExact(reinterpret_cast<quint8*>(tail.data()), static_cast<size_t>(tail.size()));
        monitor.Advance(inode.tailSize);
        WriteInode(*node, tail);
    }
    pool.Finish();
}

void NErofsBuilder::AddPiece(NFileState& state, std::span<const quint8> data, const std::vector<quint8>& packed)
{
    constexpr quint32 IS_COUNT = 0x800;
    const quint32 clusters = static_cast<quint32>(AlignUp(data.size(), BLOCK_SIZE) / BLOCK_SIZE);
    const quint32 start = GetNextBlock();
    NByteBuilder index;
    if(packed.empty())
    {
        for(quint32 cluster = 0; cluster < clusters; cluster++)
        {
            index.AddLe(STORED_TYPE);
            index.AddLe(quint16{ 0 });
            index.AddLe(start + cluster);
        }
        this->out.Write(data);
        WriteZeros(clusters * BLOCK_SIZE - data.size());
        state.blocks += clusters;
    }
    else
    {
        const quint32 blocks = static_cast<quint32>(AlignUp(packed.size(), BLOCK_SIZE) / BLOCK_SIZE);
        index.AddLe(PACKED_TYPE);
        index.AddLe(quint16{ 0 });
        index.AddLe(start);
        // The others tell how far the start and the next piece are.
        for(quint32 cluster = 1; cluster < clusters; cluster++)
        {
            index.AddLe(FOLLOWING_TYPE);
            index.AddLe(quint16{ 0 });
            index.AddLe(static_cast<quint16>(cluster == 1 ? blocks | IS_COUNT : cluster));
            index.AddLe(static_cast<quint16>(clusters - cluster));
        }
        // The data is at the end of its blocks, which lets the kernel unpack it in place.
        WriteZeros(blocks * BLOCK_SIZE - packed.size());
        this->out.Write(packed);
        state.blocks += blocks;
        state.hasPacked = true;
    }
    state.index.insert(state.index.end(), index.GetBytes().begin(), index.GetBytes().end());
}

// extra: what follows the inode
void NErofsBuilder::WriteInode(const NPackNode& node, const QByteArray& extra)
{
    constexpr quint16 IS_LARGE = 1;
    constexpr quint16 LAYOUT_PLAIN = 0 << 1;
    constexpr quint16 LAYOUT_PACKED = 1 << 1;
    constexpr quint16 LAYOUT_TAIL = 2 << 1;
    constexpr quint16 HAS_LARGE_PIECES = 2;
    const NInode& inode = this->inodes[node.index];
    NByteBuilder bytes;
    bytes.AddLe(static_cast<quint16>(IS_LARGE | (inode.isPacked ? LAYOUT_PACKED : inode.tailSize > 0 ? LAYOUT_TAIL
                                                                                                     : LAYOUT_PLAIN)));
    bytes.AddLe(quint16{ 0 }); // attributes
    bytes.AddLe(static_cast<quint16>(NUnixNode::GetMode(node)));
    bytes.AddLe(quint16{ 0 });
    bytes.AddLe(inode.size);
    bytes.AddLe(inode.start);
    bytes.AddLe(static_cast<quint32>(node.index + 1));
    bytes.AddLe(quint64{ 0 }); // owner and group
    bytes.AddLe(static_cast<quint64>(NUnixNode::GetTime(node)));
    bytes.AddLe(quint32{ 0 });
    bytes.AddLe(NUnixNode::GetLinkCount(node));
    bytes.Pad(INODE_SIZE);
    if(inode.isPacked)
    {
        bytes.AddLe(quint32{ 0 });
        bytes.AddLe(HAS_LARGE_PIECES);
        bytes.AddU8(FindMethod(this->method).number);
        bytes.Pad(MAP_HEADER_SIZE);
    }
    bytes.AddBytes(extra);
    this->out.WriteAt(inode.offset, bytes.GetBytes());
}

void NErofsBuilder::WriteSuper()
{
    constexpr quint32 MAGIC = 0xE0F5E1E2;
    constexpr quint32 HAS_SUM = 1;
    constexpr quint8 BLOCK_SHIFT = 12;
    constexpr quint32 HAS_PADDING = 1;
    constexpr quint32 HAS_SETTINGS = 2;
    constexpr size_t SETTINGS_PLACE = 128;
    constexpr size_t SUM_PLACE = 4;
    constexpr quint16 MAX_DISTANCE = 65535;
    constexpr quint8 MIN_WINDOW_SHIFT = 10;
    const bool isPacked = this->method != NBlockMethod::STORED;
    const quint8 number = FindMethod(this->method).number;
    NByteBuilder super;
    super.AddLe(MAGIC);
    super.AddLe(quint32{ 0 });
    super.AddLe(HAS_SUM);
    super.AddU8(BLOCK_SHIFT);
    super.AddU8(0);
    super.AddLe(static_cast<quint16>(GetNumber(this->tree.GetRoot())));
    super.AddLe(static_cast<quint64>(this->inodes.size()));
    super.AddLe(static_cast<quint64>(NTimeEncoder::ToUnix(QDateTime::currentDateTimeUtc())));
    super.AddLe(quint32{ 0 });
    super.AddLe(GetNextBlock());
    super.AddLe(quint64{ 0 }); // the start of the inodes and of the attributes
    super.AddBytes(QUuid::createUuid().toRfc4122());
    super.AddBytes(QByteArray(16, '\0')); // name
    super.AddLe(isPacked ? HAS_PADDING | HAS_SETTINGS : 0U);
    super.AddLe(static_cast<quint16>(isPacked ? 1 << number : 0));
    super.Pad(SETTINGS_PLACE);
    NByteBuilder settings;
    switch(this->method)
    {
    case NBlockMethod::LZ4:
        settings.AddLe(MAX_DISTANCE);
        settings.AddLe(static_cast<quint16>(this->pieceSize / BLOCK_SIZE));
        settings.AddBytes(QByteArray(10, '\0'));
        break;
    case NBlockMethod::LZMA_MICRO:
        settings.AddLe(static_cast<quint32>(this->pieceSize));
        settings.AddBytes(QByteArray(10, '\0'));
        break;
    case NBlockMethod::ZSTD:
        settings.AddU8(0);
        settings.AddU8(static_cast<quint8>(std::countr_zero(this->pieceSize) - MIN_WINDOW_SHIFT));
        settings.AddBytes(QByteArray(4, '\0'));
        break;
    default:
        break;
    }
    if(isPacked)
    {
        super.AddLe(static_cast<quint16>(settings.GetBytes().size()));
        super.AddBytes(settings.GetBytes());
    }
    super.Pad(BLOCK_SIZE - SUPER_OFFSET);
    // This sum is not inverted at the end.
    const quint32 sum = ~NCrc32c::Get(QByteArray(super.GetBytes()));
    std::array<quint8, sizeof(quint32)> sumBytes;
    qToLittleEndian(sum, sumBytes.data());
    super.SetBytes(SUM_PLACE, sumBytes);
    this->out.WriteAt(SUPER_OFFSET, super.GetBytes());
}

void NErofsBuilder::WriteZeros(quint64 size)
{
    constexpr quint64 PART = 64 * 1024;
    const std::vector<quint8> zeros(static_cast<size_t>(std::min(size, PART)));
    while(size > 0)
    {
        const size_t part = static_cast<size_t>(std::min(size, PART));
        this->out.Write(zeros.data(), part);
        size -= part;
    }
}

}
