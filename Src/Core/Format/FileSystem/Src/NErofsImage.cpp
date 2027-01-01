#include "NErofsImage.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NBlockImage.h"
#include "NBlockUnpacker.h"
#include "NByteParser.h"
#include "NMemorySource.h"
#include "NPieceSource.h"
#include "NRunSource.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 HAS_PADDING = 1; // packed data ends with its block, and zeros come first
constexpr quint32 HAS_LARGE_BLOCKS = 0x80;
constexpr quint32 HAS_META_FILE = 0x100;
constexpr quint32 KNOWN_FEATURES = 0x1FF;

// Flags of a packed file
constexpr quint16 HAS_LIST = 1; // for the layout with the full index
constexpr quint16 HAS_SHORT_ITEMS = 1;
constexpr quint16 HAS_LARGE_PIECES_1 = 2;
constexpr quint16 HAS_LARGE_PIECES_2 = 4;
constexpr quint16 HAS_TAIL = 8;
constexpr quint16 IS_ROTATED = 0x10;
constexpr quint16 HAS_SHARED_TAIL = 0x20;

constexpr quint8 STORED_TYPE = 0;
constexpr quint8 FOLLOWING_TYPE = 2;
constexpr quint8 SECOND_TYPE = 3;
constexpr quint32 IS_COUNT = 0x800; // the number is the count of packed blocks

constexpr quint64 MAX_PIECE = 64ULL * 1024 * 1024;
constexpr quint64 MAX_PACKED = 16ULL * 1024 * 1024;
constexpr quint64 MAX_CLUSTERS = 64ULL * 1024 * 1024; // that is at least 256 GB in one file
constexpr quint64 META_FLAG = 1ULL << 63;

[[nodiscard]] constexpr quint64 AlignUp(quint64 value, quint64 unit)
{
    return (value + unit - 1) / unit * unit;
}

}

NErofsImage::NErofsImage(NFileReaderPtr newFile)
    : file(std::move(newFile))
{
    constexpr quint64 SUPER_OFFSET = 1024;
    constexpr quint64 SUPER_SIZE = 144;
    constexpr unsigned MIN_SHIFT = 9;
    constexpr unsigned MAX_SHIFT = 16;
    constexpr unsigned MAX_DIRECTORY_SHIFT = 8;
    NByteParser parser(this->file->ReadBlock(SUPER_OFFSET, SUPER_SIZE));
    parser.Seek(12);
    this->blockShift = parser.ReadU8();
    parser.Skip(1);
    this->root = parser.ReadLe16();
    parser.Skip(sizeof(quint64));
    this->firstSecond = static_cast<qint64>(parser.ReadLe64());
    parser.Seek(40);
    const quint64 metaBlock = parser.ReadLe32();
    parser.Seek(80);
    this->features = parser.ReadLe32();
    parser.Seek(90);
    const unsigned directoryShift = parser.ReadU8();
    parser.Seek(96);
    const quint64 sharedInode = parser.ReadLe64();
    parser.Seek(112);
    const quint64 longRoot = parser.ReadLe64();
    parser.Seek(128);
    const quint64 metaInode = parser.ReadLe64();
    if(this->blockShift < MIN_SHIFT || this->blockShift > MAX_SHIFT || directoryShift > MAX_DIRECTORY_SHIFT)
    {
        ThrowDamaged();
    }
    if((this->features & ~KNOWN_FEATURES) != 0)
    {
        ThrowUnsupported(QStringLiteral("EROFS"));
    }
    this->root = (this->features & HAS_LARGE_BLOCKS) != 0 && longRoot != 0 ? longRoot : this->root;
    this->blockSize = 1ULL << this->blockShift;
    this->directoryBlockSize = this->blockSize << directoryShift;
    this->metaOffset = metaBlock * this->blockSize;

    // Both of these files are read at any place.
    const auto openInside = [this](quint64 number)
    {
        const NInode inode = ReadInode(number);
        NFileReaderPtr opened;
        if(inode.layout != NLayout::PACKED && inode.layout != NLayout::PACKED_SMALL)
        {
            QByteArray all(static_cast<qsizetype>(std::min(inode.size, MAX_PIECE)), Qt::Uninitialized);
            OpenData(inode)->ReadExact(reinterpret_cast<quint8*>(all.data()), static_cast<size_t>(all.size()));
            opened = std::make_shared<NFileReader>(this->file, static_cast<quint64>(all.size()), [all](quint64 offset, quint8* out, size_t size)
                                                   {
                                                       const size_t count = offset < static_cast<quint64>(all.size()) ? static_cast<size_t>(std::min<quint64>(size, static_cast<quint64>(all.size()) - offset)) : 0;
                                                       std::memcpy(out, all.constData() + offset, count);
                                                       return count;
                                                   });
            return opened;
        }
        constexpr size_t KEPT = 8;
        struct NKept
        {
            std::mutex mutex;
            std::deque<std::pair<size_t, std::shared_ptr<const std::vector<quint8>>>> blocks;
        };
        const auto extents = std::make_shared<const std::vector<NExtentItem>>(ReadExtents(inode));
        const auto kept = std::make_shared<NKept>();
        opened = std::make_shared<NFileReader>(this->file, inode.size, [this, extents, kept, fileSize = inode.size](quint64 offset, quint8* out, size_t size)
                                               {
                                                   size_t count = 0;
                                                   while(count < size && offset + count < fileSize)
                                                   {
                                                       const quint64 position = offset + count;
                                                       const auto next = std::ranges::upper_bound(*extents, position, {}, &NExtentItem::position);
                                                       if(next == extents->begin())
                                                       {
                                                           ThrowDamaged();
                                                       }
                                                       const size_t index = static_cast<size_t>(next - extents->begin()) - 1;
                                                       const NExtentItem& extent = extents->at(index);
                                                       const quint64 end = next == extents->end() ? fileSize : next->position;
                                                       std::shared_ptr<const std::vector<quint8>> block;
                                                       {
                                                           const std::scoped_lock lock(kept->mutex);
                                                           const auto known = std::ranges::find(kept->blocks, index, [](const auto& item)
                                                                                                {
                                                                                                    return item.first;
                                                                                                });
                                                           block = known != kept->blocks.end() ? known->second : nullptr;
                                                       }
                                                       if(!block)
                                                       {
                                                           block = std::make_shared<const std::vector<quint8>>(Unpack(extent, end - extent.position));
                                                           const std::scoped_lock lock(kept->mutex);
                                                           kept->blocks.emplace_back(index, block);
                                                           if(kept->blocks.size() > KEPT)
                                                           {
                                                               kept->blocks.pop_front();
                                                           }
                                                       }
                                                       const size_t start = static_cast<size_t>(position - extent.position);
                                                       if(start >= block->size())
                                                       {
                                                           ThrowDamaged();
                                                       }
                                                       const size_t part = std::min(size - count, block->size() - start);
                                                       std::memcpy(out + count, block->data() + start, part);
                                                       count += part;
                                                   }
                                                   return count;
                                               });
        return opened;
    };
    if((this->features & HAS_META_FILE) != 0 && metaInode != 0)
    {
        this->meta = openInside(metaInode);
    }
    constexpr quint32 HAS_SHARED_FILE = 0x20;
    if((this->features & HAS_SHARED_FILE) != 0 && sharedInode != 0)
    {
        this->shared = openInside(sharedInode);
    }
}

quint64 NErofsImage::GetRoot() const
{
    return this->root;
}

quint64 NErofsImage::GetDirectoryBlockSize() const
{
    return this->directoryBlockSize;
}

const NFileReaderPtr& NErofsImage::GetContainer(bool isInMeta) const
{
    if(isInMeta && !this->meta)
    {
        ThrowDamaged();
    }
    return isInMeta ? this->meta : this->file;
}

NErofsImage::NInode NErofsImage::ReadInode(quint64 number) const
{
    constexpr unsigned INODE_SHIFT = 5;
    constexpr quint64 SMALL_SIZE = 32;
    constexpr quint64 LARGE_SIZE = 64;
    constexpr quint16 IS_LARGE = 1;
    constexpr quint16 HAS_ONE_LINK = 16;
    constexpr quint64 FIRST_ATTRIBUTE_SIZE = 12;
    constexpr quint64 ATTRIBUTE_SIZE = 4;
    constexpr unsigned LAYOUT_COUNT = 5;
    const bool isInMeta = (number & META_FLAG) != 0;
    const quint64 index = number & ~META_FLAG;
    const NFileReaderPtr& container = GetContainer(isInMeta);
    if(index > container->GetSize() >> INODE_SHIFT)
    {
        ThrowDamaged();
    }
    const quint64 offset = (isInMeta ? 0 : this->metaOffset) + (index << INODE_SHIFT);
    NByteParser parser(container->Peek(offset, LARGE_SIZE));
    const quint16 format = parser.ReadLe16();
    const quint16 attributeCount = parser.ReadLe16();
    const unsigned layout = (format >> 1) & 7;
    if(layout >= LAYOUT_COUNT)
    {
        ThrowUnsupported(QStringLiteral("EROFS"));
    }
    NInode inode;
    inode.isInMeta = isInMeta;
    inode.layout = static_cast<NLayout>(layout);
    inode.mode = parser.ReadLe16();
    const quint16 linksOrStart = parser.ReadLe16();
    quint64 highStart = 0;
    const bool isLarge = (format & IS_LARGE) != 0;
    if(isLarge)
    {
        inode.size = parser.ReadLe64();
        inode.start = parser.ReadLe32();
        parser.Seek(32);
        inode.seconds = static_cast<qint64>(parser.ReadLe64());
        parser.Seek(44);
        inode.linkCount = parser.ReadLe32();
        highStart = linksOrStart;
    }
    else
    {
        inode.size = parser.ReadLe32();
        inode.seconds = this->firstSecond + parser.ReadLe32();
        inode.start = parser.ReadLe32();
        const bool hasOneLink = (format & HAS_ONE_LINK) != 0;
        inode.linkCount = hasOneLink ? 1 : linksOrStart;
        highStart = hasOneLink ? linksOrStart : 0;
    }
    if((this->features & HAS_LARGE_BLOCKS) != 0)
    {
        inode.start |= highStart << 32;
    }
    inode.end = offset + (isLarge ? LARGE_SIZE : SMALL_SIZE) + (attributeCount > 0 ? FIRST_ATTRIBUTE_SIZE + (attributeCount - 1) * ATTRIBUTE_SIZE : 0);
    return inode;
}

NSourcePtr NErofsImage::OpenData(const NInode& inode) const
{
    NSourcePtr source;
    switch(inode.layout)
    {
    case NLayout::PLAIN:
    case NLayout::TAIL:
    {
        constexpr quint32 HOLE = 0xFFFFFFFF;
        const quint64 blocks = (inode.size + this->blockSize - 1) >> this->blockShift;
        const quint64 tailStart = inode.layout == NLayout::TAIL && blocks > 0 ? (blocks - 1) << this->blockShift : inode.size;
        const quint64 tailSize = inode.size - tailStart;
        std::vector<NFilePiece> pieces;
        pieces.push_back({ tailStart, inode.start == HOLE ? std::nullopt : std::optional(inode.start << this->blockShift), false });
        pieces.push_back({ tailSize, inode.end, inode.isInMeta && tailSize > 0 });
        source = NPieceSource::Open(this->file, std::move(pieces), [this, offset = inode.end, tailSize](size_t)
                                    {
                                        const QByteArray tail = this->meta->ReadBlock(offset, tailSize);
                                        return std::vector<quint8>(tail.begin(), tail.end());
                                    });
        break;
    }
    case NLayout::CHUNKS:
        source = OpenChunks(inode);
        break;
    case NLayout::PACKED:
    case NLayout::PACKED_SMALL:
        source = OpenPacked(inode);
        break;
    }
    return source;
}

NSourcePtr NErofsImage::OpenChunks(const NInode& inode) const
{
    constexpr quint64 SHIFT_MASK = 0x1F;
    constexpr quint64 HAS_INDEX = 0x20;
    constexpr quint64 HAS_HIGH_BITS = 0x40;
    constexpr quint64 INDEX_SIZE = 8;
    constexpr quint64 BLOCK_SIZE = 4;
    constexpr quint64 HOLE = 0xFFFFFFFF;
    const quint64 chunkSize = 1ULL << (this->blockShift + (inode.start & SHIFT_MASK));
    const quint64 count = inode.size / chunkSize + (inode.size % chunkSize != 0 ? 1 : 0);
    const bool hasIndex = (inode.start & HAS_INDEX) != 0;
    const quint64 itemSize = hasIndex ? INDEX_SIZE : BLOCK_SIZE;
    if(count > this->file->GetSize() / itemSize)
    {
        ThrowDamaged();
    }
    NByteParser parser(GetContainer(inode.isInMeta)->ReadBlock(AlignUp(inode.end, itemSize), count * itemSize));
    std::vector<NDataRun> runs;
    quint64 left = inode.size;
    for(quint64 index = 0; index < count; index++)
    {
        const quint64 size = std::min(left, chunkSize);
        left -= size;
        quint64 high = 0;
        if(hasIndex)
        {
            high = parser.ReadLe16();
            if(parser.ReadLe16() != 0)
            {
                ThrowUnsupported(QStringLiteral("EROFS with several files"));
            }
        }
        const quint64 low = parser.ReadLe32();
        const quint64 block = low | ((inode.start & HAS_HIGH_BITS) != 0 ? high << 32 : 0);
        runs.push_back({ low == HOLE ? std::nullopt : std::optional(block << this->blockShift), size });
    }
    NSourcePtr source = std::make_unique<NRunSource>(this->file, std::move(runs));
    return source;
}

NSourcePtr NErofsImage::OpenPacked(const NInode& inode) const
{
    const auto extents = std::make_shared<const std::vector<NExtentItem>>(ReadExtents(inode));
    std::vector<NFilePiece> pieces;
    for(size_t index = 0; index < extents->size(); index++)
    {
        const NExtentItem& extent = extents->at(index);
        const quint64 end = index + 1 < extents->size() ? extents->at(index + 1).position : inode.size;
        pieces.push_back({ end - extent.position, std::nullopt, extent.kind != NExtentItem::NKind::HOLE });
    }
    const auto sizes = std::make_shared<std::vector<quint64>>();
    for(const NFilePiece& piece : pieces)
    {
        if(piece.isPacked && piece.size > MAX_PIECE)
        {
            ThrowDamaged();
        }
        sizes->push_back(piece.size);
    }
    NSourcePtr source = NPieceSource::Open(this->file, std::move(pieces), [this, extents, sizes](size_t index)
                                           {
                                               std::vector<quint8> block = Unpack(extents->at(index), sizes->at(index));
                                               return block;
                                           });
    return source;
}

std::vector<quint8> NErofsImage::Unpack(const NExtentItem& extent, quint64 size) const
{
    constexpr std::array METHODS{ NBlockMethod::LZ4, NBlockMethod::LZMA_MICRO, NBlockMethod::DEFLATE, NBlockMethod::ZSTD };
    std::vector<quint8> data;
    const quint64 containerSize = extent.kind == NExtentItem::NKind::SHARED && this->shared ? this->shared->GetSize() : this->file->GetSize();
    if(size > MAX_PIECE || extent.packedSize > MAX_PACKED || extent.offset > containerSize || (extent.kind != NExtentItem::NKind::PACKED && size > containerSize))
    {
        ThrowDamaged();
    }
    switch(extent.kind)
    {
    case NExtentItem::NKind::HOLE:
        data.resize(static_cast<size_t>(size));
        break;
    case NExtentItem::NKind::SHARED:
    {
        if(!this->shared)
        {
            ThrowDamaged();
        }
        data.resize(static_cast<size_t>(size));
        if(this->shared->ReadAt(extent.offset, data.data(), data.size()) != data.size())
        {
            ThrowDamaged();
        }
        break;
    }
    case NExtentItem::NKind::STORED:
    {
        const QByteArray stored = GetContainer(extent.isInMeta)->ReadBlock(extent.offset, size);
        data.assign(stored.begin(), stored.end());
        break;
    }
    case NExtentItem::NKind::ROTATED:
    {
        const QByteArray stored = this->file->ReadBlock(extent.offset, std::max(AlignUp(size, this->blockSize), extent.packedSize));
        const quint64 start = extent.position & (this->blockSize - 1);
        data.resize(static_cast<size_t>(size));
        for(size_t index = 0; index < data.size(); index++)
        {
            data[index] = static_cast<quint8>(stored.at(static_cast<qsizetype>((start + index) % static_cast<quint64>(stored.size()))));
        }
        break;
    }
    case NExtentItem::NKind::PACKED:
    {
        const QByteArray packed = GetContainer(extent.isInMeta)->Peek(extent.offset, static_cast<size_t>(extent.packedSize));
        std::span<const quint8> bytes(reinterpret_cast<const quint8*>(packed.constData()), static_cast<size_t>(packed.size()));
        if((this->features & HAS_PADDING) != 0)
        {
            const auto first = std::ranges::find_if(bytes, [](quint8 value)
                                                    {
                                                        return value != 0;
                                                    });
            bytes = bytes.subspan(static_cast<size_t>(first - bytes.begin()));
        }
        if(extent.method >= METHODS.size())
        {
            ThrowUnsupported(QStringLiteral("EROFS"));
        }
        data = NBlockUnpacker::UnpackAll(METHODS[extent.method], bytes, static_cast<size_t>(size));
        break;
    }
    }
    return data;
}

std::vector<NErofsImage::NExtentItem> NErofsImage::ReadExtents(const NInode& inode) const
{
    constexpr quint64 HEADER_SIZE = 8;
    constexpr quint64 FULL_INDEX_GAP = 8;
    constexpr quint8 IS_ALL_SHARED = 0x80;
    constexpr quint8 SHIFT_MASK = 15;
    constexpr unsigned METHOD_BITS = 4;
    constexpr quint8 METHOD_MASK = 15;
    const quint64 mapOffset = AlignUp(inode.end, HEADER_SIZE);
    const NFileReader& container = *GetContainer(inode.isInMeta);
    const QByteArray header = container.ReadBlock(mapOffset, HEADER_SIZE);
    NByteParser parser(header);
    NMap map;
    map.tailOffset = parser.ReadLe32();
    map.tailSize = static_cast<quint16>(map.tailOffset >> 16);
    map.flags = parser.ReadLe16();
    map.methods = parser.ReadU8();
    const quint8 clusterBits = parser.ReadU8();

    std::vector<NExtentItem> extents;
    if(inode.layout == NLayout::PACKED && (map.flags & HAS_LIST) != 0)
    {
        map.clusterShift = this->blockShift + (clusterBits & SHIFT_MASK);
        map.highOffset = quint64{ qFromLittleEndian<quint16>(header.constData() + 6) };
        extents = ReadExtentList(inode, map, mapOffset + HEADER_SIZE);
        return extents;
    }
    if((clusterBits & IS_ALL_SHARED) != 0)
    {
        NExtentItem extent;
        extent.kind = NExtentItem::NKind::SHARED;
        extent.offset = qFromLittleEndian<quint64>(header.constData()) & ~(1ULL << 63);
        extents.push_back(extent);
        return extents;
    }
    map.clusterShift = this->blockShift + (clusterBits & SHIFT_MASK);
    const quint64 count = (inode.size >> map.clusterShift) + ((inode.size & ((1ULL << map.clusterShift) - 1)) != 0 ? 1 : 0);
    if(count == 0 || count > MAX_CLUSTERS || count * 2 > this->file->GetSize())
    {
        ThrowDamaged();
    }
    std::vector<NCluster> clusters(count);
    const quint64 indexEnd = inode.layout == NLayout::PACKED ? ReadFullIndex(container, clusters, mapOffset + HEADER_SIZE + FULL_INDEX_GAP) : ReadSmallIndex(container, clusters, mapOffset + HEADER_SIZE, map);

    for(quint64 index = 0; index < count; index++)
    {
        const NCluster& cluster = clusters[index];
        if(cluster.type == FOLLOWING_TYPE)
        {
            continue;
        }
        NExtentItem extent;
        extent.position = (index << map.clusterShift) + cluster.start;
        if(extent.position >= inode.size)
        {
            break;
        }
        if(extents.empty() ? extent.position != 0 : extent.position < extents.back().position)
        {
            ThrowDamaged();
        }
        if(!extents.empty() && extent.position == extents.back().position)
        {
            extents.pop_back();
        }
        const bool isSecond = cluster.type == SECOND_TYPE;
        extent.method = isSecond ? map.methods >> METHOD_BITS : map.methods & METHOD_MASK;
        extent.offset = cluster.block << this->blockShift;
        const bool canBeLarge = (map.flags & (cluster.type == STORED_TYPE || isSecond ? HAS_LARGE_PIECES_2 : HAS_LARGE_PIECES_1)) != 0;
        quint64 blocks = 1;
        if(canBeLarge && index + 1 < count)
        {
            const NCluster& next = clusters[index + 1];
            blocks = next.type == FOLLOWING_TYPE && next.blockCount != 0 ? next.blockCount : 1ULL << (map.clusterShift - this->blockShift);
        }
        extent.packedSize = blocks << this->blockShift;
        if(cluster.type == STORED_TYPE)
        {
            extent.kind = (map.flags & IS_ROTATED) != 0 ? NExtentItem::NKind::ROTATED : NExtentItem::NKind::STORED;
        }
        map.highOffset = cluster.block;
        extents.push_back(extent);
    }
    if(extents.empty())
    {
        ThrowDamaged();
    }
    NExtentItem& last = extents.back();
    if((map.flags & HAS_SHARED_TAIL) != 0)
    {
        last.kind = NExtentItem::NKind::SHARED;
        last.offset = map.tailOffset | (inode.layout == NLayout::PACKED ? map.highOffset << 32 : 0); // the small index has no place for it
    }
    else if((map.flags & HAS_TAIL) != 0)
    {
        last.offset = indexEnd;
        last.packedSize = map.tailSize;
        last.isInMeta = inode.isInMeta;
        if(last.kind == NExtentItem::NKind::ROTATED)
        {
            last.kind = NExtentItem::NKind::STORED;
        }
    }
    return extents;
}

quint64 NErofsImage::ReadFullIndex(const NFileReader& container, std::vector<NCluster>& clusters, quint64 offset) const
{
    constexpr quint64 ITEM_SIZE = 8;
    constexpr quint16 TYPE_MASK = 3;
    const quint64 size = clusters.size() * ITEM_SIZE;
    NByteParser parser(container.ReadBlock(offset, size));
    for(NCluster& cluster : clusters)
    {
        cluster.type = static_cast<quint8>(parser.ReadLe16() & TYPE_MASK);
        cluster.start = parser.ReadLe16();
        const quint32 value = parser.ReadLe32();
        cluster.block = value;
        if(cluster.type == FOLLOWING_TYPE)
        {
            cluster.blockCount = (value & IS_COUNT) != 0 ? value & (IS_COUNT - 1) : 0;
        }
    }
    return offset + size;
}

// Packs of 2 clusters in 8 bytes come first and last. Packs of 16 clusters in 32 bytes can be between them.
quint64 NErofsImage::ReadSmallIndex(const NFileReader& container, std::vector<NCluster>& clusters, quint64 offset, const NMap& map) const
{
    constexpr quint64 LARGE_PACK = 32;
    constexpr size_t LARGE_COUNT = 16;
    constexpr quint64 SMALL_PACK = 8;
    constexpr size_t SMALL_COUNT = 2;
    constexpr quint64 ITEM_SIZE = 4;
    const size_t count = clusters.size();
    const size_t firstCount = std::min<size_t>(count, (LARGE_PACK - offset % LARGE_PACK) / ITEM_SIZE % (LARGE_PACK / ITEM_SIZE));
    const size_t middleCount = (map.flags & HAS_SHORT_ITEMS) != 0 ? (count - firstCount) / LARGE_COUNT * LARGE_COUNT : 0;
    size_t index = 0;
    quint64 position = offset;
    while(index < count)
    {
        const bool isLarge = index >= firstCount && index < firstCount + middleCount;
        const size_t packCount = isLarge ? LARGE_COUNT : SMALL_COUNT;
        const quint64 packSize = isLarge ? LARGE_PACK : SMALL_PACK;
        ReadPack(std::span(clusters).subspan(index, std::min(packCount, count - index)), container.ReadBlock(position, packSize), map);
        index += packCount;
        position += packSize;
    }
    return position;
}

void NErofsImage::ReadPack(std::span<NCluster> clusters, const QByteArray& pack, const NMap& map) const
{
    constexpr unsigned MIN_BITS = 12;
    constexpr quint32 TYPE_MASK = 3;
    constexpr size_t BLOCK_SIZE = sizeof(quint32);
    constexpr qsizetype LARGE_PACK = 32;
    const bool isLarge = pack.size() == LARGE_PACK;
    const size_t packCount = isLarge ? 16 : 2;
    const unsigned itemBits = static_cast<unsigned>((static_cast<size_t>(pack.size()) - BLOCK_SIZE) * 8 / packCount);
    const unsigned valueBits = std::max(map.clusterShift, MIN_BITS);
    if(valueBits + 2 > itemBits)
    {
        ThrowDamaged();
    }
    const quint64 firstBlock = qFromLittleEndian<quint32>(pack.constData() + pack.size() - BLOCK_SIZE);
    QByteArray padded = pack;
    padded.append(4, '\0');
    const bool hasLargePieces = (map.flags & (HAS_LARGE_PIECES_1 | HAS_LARGE_PIECES_2)) != 0;
    // Each pack has the number of a block. Counting from there gives the others.
    quint64 blocks = 0;
    for(size_t index = 0; index < clusters.size(); index++)
    {
        const size_t bit = index * itemBits;
        const quint32 value = qFromLittleEndian<quint32>(padded.constData() + bit / 8) >> (bit % 8);
        NCluster& cluster = clusters[index];
        cluster.type = static_cast<quint8>((value >> valueBits) & TYPE_MASK);
        const quint32 number = value & ((1U << valueBits) - 1);
        if(cluster.type == FOLLOWING_TYPE)
        {
            if((number & IS_COUNT) != 0)
            {
                cluster.blockCount = number & (IS_COUNT - 1);
                blocks += cluster.blockCount;
            }
            continue;
        }
        cluster.start = number;
        if(!hasLargePieces)
        {
            // The number of the pack belongs to the block before its first piece.
            blocks++;
            cluster.block = firstBlock + blocks;
            continue;
        }
        cluster.block = firstBlock + blocks;
        // The next cluster tells the size. Without that, it is one block.
        const size_t nextBit = bit + itemBits;
        bool isNextCount = false;
        if(index + 1 < packCount)
        {
            const quint32 nextValue = qFromLittleEndian<quint32>(padded.constData() + nextBit / 8) >> (nextBit % 8);
            isNextCount = ((nextValue >> valueBits) & TYPE_MASK) == FOLLOWING_TYPE && (nextValue & IS_COUNT) != 0;
        }
        blocks += isNextCount ? 0 : 1;
    }
}

// The newest form: a list of pieces instead of an index
std::vector<NErofsImage::NExtentItem> NErofsImage::ReadExtentList(const NInode& inode, const NMap& map, quint64 offset) const
{
    constexpr unsigned ITEM_SHIFT_BITS = 1;
    constexpr unsigned ITEM_SHIFT_MASK = 3;
    constexpr quint64 MIN_ITEM = 4;
    constexpr quint64 ITEM_WITH_BLOCK = 8;
    constexpr quint64 LARGE_ITEM = 32;
    constexpr quint32 SIZE_MASK = (1U << 24) - 1;
    constexpr unsigned METHOD_SHIFT = 28;
    const quint64 itemSize = MIN_ITEM << ((map.flags >> ITEM_SHIFT_BITS) & ITEM_SHIFT_MASK);
    const bool hasPositions = itemSize > ITEM_WITH_BLOCK;
    const NFileReader& container = *GetContainer(inode.isInMeta);
    quint64 position = AlignUp(offset, itemSize);
    const quint64 clusterSize = 1ULL << map.clusterShift;
    const quint64 count = hasPositions ? map.tailOffset | (map.highOffset << 32) : (inode.size + clusterSize - 1) >> map.clusterShift;
    if(count == 0 || count > MAX_CLUSTERS || count * itemSize > this->file->GetSize())
    {
        ThrowDamaged();
    }
    quint64 nextOffset = 0;
    if(itemSize == MIN_ITEM)
    {
        nextOffset = qFromLittleEndian<quint64>(container.ReadBlock(position, sizeof(quint64)).constData());
        position += sizeof(quint64);
    }
    NByteParser parser(container.ReadBlock(position, count * itemSize));
    std::vector<NExtentItem> extents;
    for(quint64 index = 0; index < count; index++)
    {
        parser.Seek(index * itemSize);
        const quint32 value = parser.ReadLe32();
        NExtentItem extent;
        extent.packedSize = value & SIZE_MASK;
        extent.position = index * clusterSize;
        if(itemSize == MIN_ITEM)
        {
            extent.offset = nextOffset;
            nextOffset += extent.packedSize;
        }
        else
        {
            extent.offset = parser.ReadLe32();
        }
        if(hasPositions)
        {
            extent.offset |= quint64{ parser.ReadLe32() } << 32;
            extent.position = parser.ReadLe32();
            extent.position |= itemSize == LARGE_ITEM ? quint64{ parser.ReadLe32() } << 32 : 0;
        }
        if(extents.empty() ? extent.position != 0 : extent.position <= extents.back().position || extent.position >= inode.size)
        {
            ThrowDamaged();
        }
        const quint32 method = value >> METHOD_SHIFT;
        if(index + 1 == count && (map.flags & HAS_SHARED_TAIL) != 0)
        {
            extent.kind = NExtentItem::NKind::SHARED;
            extent.offset = value | (itemSize > MIN_ITEM ? extent.offset << 32 : 0);
            extent.packedSize = 0;
        }
        else if(extent.packedSize == 0)
        {
            extent.kind = NExtentItem::NKind::HOLE;
        }
        else if(method == 0)
        {
            const bool isRotated = (map.flags & IS_ROTATED) != 0 && extent.offset % this->blockSize == 0;
            extent.kind = isRotated ? NExtentItem::NKind::ROTATED : NExtentItem::NKind::STORED;
        }
        else
        {
            extent.method = static_cast<quint8>(method - 1);
        }
        extents.push_back(extent);
    }
    return extents;
}

}
