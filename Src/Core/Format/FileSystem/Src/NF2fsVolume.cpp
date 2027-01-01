#include "NF2fsVolume.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NBlockUnpacker.h"
#include "NCrc32.h"
#include "NFuzzMode.h"
#include "NMemorySource.h"
#include "NNameDecoder.h"
#include "NPieceSource.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 SUPER_OFFSET = 1024;
constexpr quint32 MAGIC = 0xF2F52010;
constexpr quint32 HAS_EXTRA_SPACE = 0x8; // features
constexpr quint32 HAS_FLEXIBLE_SPACE = 0x40;
constexpr quint32 HAS_PACKED_FILES = 0x2000;

constexpr quint32 HOLE = 0;
constexpr quint32 NEW_BLOCK = 0xFFFFFFFF; // reserved, but never written
constexpr quint32 PACKED_START = 0xFFFFFFFE;

constexpr quint64 INODE_ADDRESSES = 360; // where the list starts in an inode
constexpr quint64 NODE_NUMBERS = 5;
constexpr quint64 FOOTER_SIZE = 24;
constexpr quint64 ADDRESS_SIZE = 4;
constexpr quint64 DIRECTORY_ITEM = 11;
constexpr quint64 NAME_SIZE = 8;
constexpr quint64 MAX_FILE_BLOCKS = 1ULL << 32;
constexpr quint64 TABLE_ITEM = 9;

}

NF2fsVolume::NF2fsVolume(NFileReaderPtr newFile)
    : file(std::move(newFile))
{
    constexpr quint64 HEADER_SIZE = 3072;
    constexpr quint32 MIN_SHIFT = 12;
    constexpr quint32 MAX_SHIFT = 16;
    constexpr quint32 MAX_SEGMENT_SHIFT = 16;
    NByteParser parser(this->file->ReadBlock(SUPER_OFFSET, HEADER_SIZE));
    parser.Seek(16);
    const quint32 blockShift = parser.ReadLe32();
    const quint32 segmentShift = parser.ReadLe32();
    parser.Seek(36);
    this->blockCount = parser.ReadLe64();
    parser.Seek(60);
    const quint32 tableSegments = parser.ReadLe32();
    parser.Seek(76);
    const quint32 checkpointBlock = parser.ReadLe32();
    parser.Skip(sizeof(quint32));
    this->tableBlock = parser.ReadLe32();
    parser.Seek(96);
    this->root = parser.ReadLe32();
    parser.Seek(1664);
    const quint32 extraCheckpointBlocks = parser.ReadLe32();
    parser.Seek(2180);
    this->features = parser.ReadLe32();
    if(blockShift < MIN_SHIFT || blockShift > MAX_SHIFT || segmentShift > MAX_SEGMENT_SHIFT)
    {
        ThrowDamaged();
    }
    this->blockSize = 1ULL << blockShift;
    this->segmentBlocks = 1ULL << segmentShift;
    this->tableBlocks = (quint64{ tableSegments } << segmentShift) / 2; // there are two copies
    ReadCheckpoint(checkpointBlock, extraCheckpointBlocks);
}

bool NF2fsVolume::IsMatch(const NFileReader& file)
{
    const QByteArray magic = file.Peek(SUPER_OFFSET, sizeof(quint32));
    return magic.size() == sizeof(quint32) && qFromLittleEndian<quint32>(magic.constData()) == MAGIC;
}

QByteArray NF2fsVolume::ReadCheckpointPack(quint64 block) const
{
    constexpr qsizetype COUNT_OFFSET = 136;
    constexpr qsizetype CHECKSUM_PLACE = 164;
    constexpr qsizetype VERSION_SIZE = 8;
    const QByteArray first = this->file->Peek(block * this->blockSize, this->blockSize);
    if(static_cast<quint64>(first.size()) < this->blockSize)
    {
        return {};
    }
    const quint32 checksumOffset = qFromLittleEndian<quint32>(first.constData() + CHECKSUM_PLACE);
    const quint32 count = qFromLittleEndian<quint32>(first.constData() + COUNT_OFFSET);
    if(checksumOffset > this->blockSize - sizeof(quint32) || count == 0 || count > this->segmentBlocks)
    {
        return {};
    }
    // The magic number is the start value, and there are no inversions.
    const quint32 checksum = ~NCrc32::Update(~MAGIC, reinterpret_cast<const quint8*>(first.constData()), checksumOffset);
    const QByteArray last = this->file->Peek((block + count - 1) * this->blockSize, static_cast<size_t>(VERSION_SIZE));
    const bool isValid = (checksum == qFromLittleEndian<quint32>(first.constData() + checksumOffset) && last == first.left(VERSION_SIZE)) || IS_FUZZING;
    return isValid ? first : QByteArray();
}

void NF2fsVolume::ReadCheckpoint(quint64 checkpointBlock, quint32 extraBlocks)
{
    constexpr quint32 WAS_UNMOUNTED = 0x1;
    constexpr quint32 HAS_SHORT_SUMMARY = 0x4;
    constexpr quint32 HAS_LARGE_TABLE = 0x400;
    constexpr quint64 FLAGS_OFFSET = 132;
    constexpr quint64 BITS_OFFSET = 192;
    constexpr quint64 ALL_SUMMARIES = 7; // from the end of the checkpoint to the first summary
    constexpr quint64 DATA_SUMMARIES = 4;
    constexpr quint64 SUMMARY_ITEM = 7;
    constexpr quint64 BLOCK_PER_ITEM = 8;
    const quint64 secondBlock = checkpointBlock + this->segmentBlocks;
    const QByteArray first = ReadCheckpointPack(checkpointBlock);
    const QByteArray second = ReadCheckpointPack(secondBlock);
    if(first.isEmpty() && second.isEmpty())
    {
        ThrowDamaged();
    }
    const auto getVersion = [](const QByteArray& pack)
    {
        return pack.isEmpty() ? 0 : qFromLittleEndian<quint64>(pack.constData());
    };
    const bool isSecond = first.isEmpty() || (!second.isEmpty() && getVersion(second) > getVersion(first));
    const quint64 start = isSecond ? secondBlock : checkpointBlock;
    const QByteArray& pack = isSecond ? second : first;

    NByteParser parser(pack);
    parser.Seek(FLAGS_OFFSET);
    const quint32 flags = parser.ReadLe32();
    const quint32 blocks = parser.ReadLe32();
    const quint32 summaryStart = parser.ReadLe32();
    parser.Seek(156);
    const quint32 usageBitsSize = parser.ReadLe32();
    const quint32 tableBitsSize = parser.ReadLe32();
    quint64 bitsOffset = BITS_OFFSET;
    if((flags & HAS_LARGE_TABLE) != 0)
    {
        bitsOffset += sizeof(quint32);
    }
    else if(extraBlocks == 0)
    {
        bitsOffset += usageBitsSize;
    }
    const quint64 packOffset = start * this->blockSize;
    if(tableBitsSize > this->segmentBlocks * this->blockSize)
    {
        ThrowDamaged();
    }
    this->tableBits = this->file->ReadBlock(packOffset + bitsOffset, tableBitsSize);

    // The list with the newest nodes is in a summary of a segment.
    const quint64 listStart = this->blockSize / BLOCK_PER_ITEM * SUMMARY_ITEM;
    if((flags & HAS_SHORT_SUMMARY) != 0)
    {
        ReadJournal(this->file->ReadBlock((start + summaryStart) * this->blockSize, this->blockSize));
    }
    else
    {
        const quint64 distance = (flags & WAS_UNMOUNTED) != 0 ? ALL_SUMMARIES : DATA_SUMMARIES;
        if(blocks < distance)
        {
            ThrowDamaged();
        }
        ReadJournal(this->file->ReadBlock((start + blocks - distance) * this->blockSize, this->blockSize).sliced(static_cast<qsizetype>(listStart)));
    }
}

void NF2fsVolume::ReadJournal(const QByteArray& data)
{
    constexpr quint64 ITEM_SIZE = 13;
    NByteParser parser(data);
    const quint16 count = parser.ReadLe16();
    if(count * ITEM_SIZE > parser.GetLeft())
    {
        ThrowDamaged();
    }
    for(quint16 index = 0; index < count; index++)
    {
        const quint32 node = parser.ReadLe32();
        parser.Skip(1 + sizeof(quint32)); // version and inode
        this->journal.insert(node, parser.ReadLe32());
    }
}

quint64 NF2fsVolume::GetOffset(quint32 block) const
{
    if(block >= this->blockCount)
    {
        ThrowDamaged();
    }
    return block * this->blockSize;
}

QByteArray NF2fsVolume::ReadNodeBlock(quint32 number) const
{
    constexpr quint64 BLOCK_PLACE = 5;
    constexpr quint8 FIRST_BIT = 0x80;
    quint32 block = 0;
    const auto newest = this->journal.constFind(number);
    if(newest != this->journal.cend())
    {
        block = *newest;
    }
    else
    {
        const quint64 itemsPerBlock = this->blockSize / TABLE_ITEM;
        const quint64 index = number / itemsPerBlock;
        if(index >= this->tableBlocks || index / 8 >= static_cast<quint64>(this->tableBits.size()))
        {
            ThrowDamaged();
        }
        quint64 place = this->tableBlock + index / this->segmentBlocks * this->segmentBlocks * 2 + index % this->segmentBlocks;
        const quint8 bits = static_cast<quint8>(this->tableBits.at(static_cast<qsizetype>(index / 8)));
        place += (bits & (FIRST_BIT >> (index % 8))) != 0 ? this->segmentBlocks : 0;
        block = qFromLittleEndian<quint32>(this->file->ReadBlock(place * this->blockSize + number % itemsPerBlock * TABLE_ITEM + BLOCK_PLACE, sizeof(quint32)).constData());
    }
    if(block == HOLE || block == NEW_BLOCK)
    {
        ThrowDamaged();
    }
    const QByteArray node = this->file->ReadBlock(GetOffset(block), this->blockSize);
    if(qFromLittleEndian<quint32>(node.constData() + this->blockSize - FOOTER_SIZE) != number)
    {
        ThrowDamaged();
    }
    return node;
}

NF2fsVolume::NInode NF2fsVolume::ReadInode(quint32 number) const
{
    constexpr quint8 HAS_ATTRIBUTES = 0x1;
    constexpr quint8 HAS_DATA = 0x2;
    constexpr quint8 HAS_NAMES = 0x4;
    constexpr quint8 HAS_EXTRA = 0x20;
    constexpr quint64 NORMAL_ATTRIBUTES = 50;
    constexpr quint64 METHOD_OFFSET = 32; // in the extra space
    constexpr quint64 EXTRA_WITH_METHOD = 34;
    constexpr quint32 IS_PACKED = 0x4;
    constexpr unsigned MIN_CLUSTER_SHIFT = 2;
    constexpr unsigned MAX_CLUSTER_SHIFT = 8;
    NInode inode;
    inode.block = ReadNodeBlock(number);
    NByteParser parser(inode.block);
    inode.mode = parser.ReadLe16();
    parser.Skip(1);
    const quint8 flags = parser.ReadU8();
    parser.Seek(12);
    inode.linkCount = parser.ReadLe32();
    inode.size = parser.ReadLe64();
    parser.Seek(48);
    inode.seconds = static_cast<qint64>(parser.ReadLe64());
    parser.Seek(80);
    const quint32 fileFlags = parser.ReadLe32();
    parser.Seek(INODE_ADDRESSES);
    quint64 extraSize = 0;
    quint64 attributeCount = (flags & (HAS_ATTRIBUTES | HAS_NAMES)) != 0 ? NORMAL_ATTRIBUTES : 0;
    if((this->features & HAS_EXTRA_SPACE) != 0 && (flags & HAS_EXTRA) != 0)
    {
        extraSize = parser.ReadLe16();
        const quint16 givenCount = parser.ReadLe16();
        attributeCount = (this->features & HAS_FLEXIBLE_SPACE) != 0 ? givenCount : attributeCount;
        if((this->features & HAS_PACKED_FILES) != 0 && extraSize >= EXTRA_WITH_METHOD && (fileFlags & IS_PACKED) != 0)
        {
            parser.Seek(INODE_ADDRESSES + METHOD_OFFSET);
            inode.method = parser.ReadU8();
            inode.clusterShift = parser.ReadU8();
            inode.isPacked = true;
            if(inode.clusterShift < MIN_CLUSTER_SHIFT || inode.clusterShift > MAX_CLUSTER_SHIFT)
            {
                ThrowDamaged();
            }
        }
    }
    const quint64 usedSize = extraSize + (attributeCount + NODE_NUMBERS) * ADDRESS_SIZE + FOOTER_SIZE;
    if(extraSize % ADDRESS_SIZE != 0 || INODE_ADDRESSES + usedSize > this->blockSize)
    {
        ThrowDamaged();
    }
    inode.firstAddress = INODE_ADDRESSES + extraSize;
    inode.addressCount = (this->blockSize - INODE_ADDRESSES - usedSize) / ADDRESS_SIZE;
    inode.hasInnerData = (flags & HAS_DATA) != 0;
    inode.hasInnerNames = (flags & HAS_NAMES) != 0;
    return inode;
}

quint64 NF2fsVolume::GetRoot() const
{
    return this->root;
}

std::optional<NVolume::NNode> NF2fsVolume::ReadNode(quint64 id)
{
    const NInode inode = ReadInode(static_cast<quint32>(id));
    std::optional<NNode> node = MakeNode(inode.mode, inode.size, inode.seconds, inode.linkCount);
    return node;
}

std::vector<NVolume::NName> NF2fsVolume::ReadNames(quint64 id)
{
    constexpr quint64 BITS_PER_ITEM = (DIRECTORY_ITEM + NAME_SIZE) * 8 + 1;
    const NInode inode = ReadInode(static_cast<quint32>(id));
    std::vector<NName> names;
    if(inode.hasInnerNames)
    {
        // The first address is not used.
        const quint64 size = (inode.addressCount - std::min<quint64>(inode.addressCount, 1)) * ADDRESS_SIZE;
        const quint64 count = size * 8 / BITS_PER_ITEM;
        const QByteArray block = inode.block.sliced(static_cast<qsizetype>(inode.firstAddress + ADDRESS_SIZE), static_cast<qsizetype>(size));
        AddNames(names, block, count, size - count * (DIRECTORY_ITEM + NAME_SIZE));
        return names;
    }
    const quint64 count = this->blockSize * 8 / BITS_PER_ITEM;
    for(const quint32 address : ReadAddresses(inode))
    {
        if(address != HOLE && address != NEW_BLOCK)
        {
            AddNames(names, this->file->ReadBlock(GetOffset(address), this->blockSize), count, this->blockSize - count * (DIRECTORY_ITEM + NAME_SIZE));
        }
    }
    return names;
}

void NF2fsVolume::AddNames(std::vector<NName>& names, const QByteArray& block, quint64 count, quint64 itemStart) const
{
    constexpr quint16 MAX_NAME = 255;
    NByteParser parser(block);
    const quint64 nameStart = itemStart + count * DIRECTORY_ITEM;
    quint64 index = 0;
    while(index < count)
    {
        const quint8 bits = static_cast<quint8>(block.at(static_cast<qsizetype>(index / 8)));
        if(((bits >> (index % 8)) & 1) == 0)
        {
            index++;
            continue;
        }
        parser.Seek(itemStart + index * DIRECTORY_ITEM + sizeof(quint32)); // after the hash
        const quint32 id = parser.ReadLe32();
        const quint16 size = parser.ReadLe16();
        if(size == 0 || size > MAX_NAME)
        {
            ThrowDamaged();
        }
        parser.Seek(nameStart + index * NAME_SIZE);
        names.push_back({ id, NNameDecoder::Decode(parser.ReadBytes(size)) });
        index += (size + NAME_SIZE - 1) / NAME_SIZE; // long names take the places of the next items
    }
}

std::vector<quint32> NF2fsVolume::ReadAddresses(const NInode& inode) const
{
    const quint64 blocks = inode.size / this->blockSize + (inode.size % this->blockSize != 0 ? 1 : 0);
    if(blocks > MAX_FILE_BLOCKS || blocks / 8 > this->blockCount * this->blockSize)
    {
        ThrowDamaged();
    }
    // A packed piece is never split between two nodes.
    const quint64 clusterMask = inode.isPacked ? (1ULL << inode.clusterShift) - 1 : 0;
    const size_t count = static_cast<size_t>(blocks);
    const size_t perNode = static_cast<size_t>(((this->blockSize - FOOTER_SIZE) / ADDRESS_SIZE) & ~clusterMask);
    std::vector<quint32> addresses;
    NByteParser parser(inode.block);
    parser.Seek(inode.firstAddress);
    const quint64 innerCount = std::min(inode.addressCount & ~clusterMask, blocks);
    for(quint64 index = 0; index < innerCount; index++)
    {
        addresses.push_back(parser.ReadLe32());
    }
    parser.Seek(this->blockSize - FOOTER_SIZE - NODE_NUMBERS * sizeof(quint32));
    constexpr std::array<int, NODE_NUMBERS> LEVELS{ 0, 0, 1, 1, 2 };
    for(const int level : LEVELS)
    {
        const quint32 number = parser.ReadLe32();
        if(addresses.size() < count)
        {
            AddNode(addresses, number, level, count, perNode);
        }
    }
    if(addresses.size() < count)
    {
        ThrowDamaged();
    }
    return addresses;
}

void NF2fsVolume::AddNode(std::vector<quint32>& addresses, quint32 number, int level, size_t count, size_t perNode) const
{
    const size_t children = static_cast<size_t>((this->blockSize - FOOTER_SIZE) / ADDRESS_SIZE);
    if(number == 0)
    {
        size_t span = perNode;
        for(int index = 0; index < level; index++)
        {
            span *= children;
        }
        addresses.resize(std::min(count, addresses.size() + span), HOLE);
        return;
    }
    NByteParser parser(ReadNodeBlock(number));
    if(level == 0)
    {
        for(size_t index = 0; index < perNode && addresses.size() < count; index++)
        {
            addresses.push_back(parser.ReadLe32());
        }
        return;
    }
    for(size_t index = 0; index < children && addresses.size() < count; index++)
    {
        AddNode(addresses, parser.ReadLe32(), level - 1, count, perNode);
    }
}

NSourcePtr NF2fsVolume::OpenData(quint64 id) const
{
    constexpr quint8 IS_ENCRYPTED = 1;
    const auto inode = std::make_shared<NInode>(ReadInode(static_cast<quint32>(id)));
    NSourcePtr source;
    if((inode->block.at(2) & IS_ENCRYPTED) != 0)
    {
        ThrowUnsupported(QStringLiteral("F2FS encryption"));
    }
    if(inode->hasInnerData)
    {
        NByteParser parser(inode->block);
        parser.Seek(inode->firstAddress + ADDRESS_SIZE);
        source = std::make_unique<NMemorySource>(parser.ReadBytes(inode->size));
        return source;
    }

    const auto addresses = std::make_shared<const std::vector<quint32>>(ReadAddresses(*inode));
    const auto starts = std::make_shared<std::vector<size_t>>(); // the first block of each piece
    std::vector<NFilePiece> pieces;
    quint64 left = inode->size;
    const size_t clusterBlocks = size_t{ 1 } << inode->clusterShift;
    size_t index = 0;
    while(index < addresses->size())
    {
        const quint32 address = addresses->at(index);
        const bool isPacked = inode->isPacked && address == PACKED_START && index % clusterBlocks == 0;
        const size_t blocks = isPacked ? std::min(clusterBlocks, addresses->size() - index) : 1;
        NFilePiece piece;
        piece.size = std::min(left, blocks * this->blockSize);
        piece.isPacked = isPacked;
        if(!isPacked && address != HOLE && address != NEW_BLOCK)
        {
            piece.offset = GetOffset(address);
        }
        left -= piece.size;
        index += blocks;
        // Joins blocks that follow each other.
        if(!isPacked && !pieces.empty() && !pieces.back().isPacked && pieces.back().offset.has_value() == piece.offset.has_value() && (!piece.offset || *pieces.back().offset + pieces.back().size == *piece.offset))
        {
            pieces.back().size += piece.size;
            continue;
        }
        pieces.push_back(piece);
        starts->push_back(index - blocks);
    }
    source = NPieceSource::Open(this->file, std::move(pieces), [this, addresses, starts, inode](size_t piece)
                                {
                                    std::vector<quint8> block = UnpackCluster(*addresses, starts->at(piece), *inode);
                                    return block;
                                });
    return source;
}

std::vector<quint8> NF2fsVolume::UnpackCluster(const std::vector<quint32>& addresses, size_t first, const NInode& inode) const
{
    constexpr std::array METHODS{ NBlockMethod::LZO, NBlockMethod::LZ4, NBlockMethod::ZSTD, NBlockMethod::LZO_RUNS };
    constexpr qsizetype HEADER_SIZE = 24;
    const size_t blocks = size_t{ 1 } << inode.clusterShift;
    QByteArray packed;
    for(size_t index = first + 1; index < std::min(addresses.size(), first + blocks); index++)
    {
        const quint32 address = addresses[index];
        if(address == HOLE || address == NEW_BLOCK)
        {
            break;
        }
        packed += this->file->ReadBlock(GetOffset(address), this->blockSize);
    }
    if(packed.size() < HEADER_SIZE || inode.method >= METHODS.size())
    {
        ThrowDamaged();
    }
    const quint32 size = qFromLittleEndian<quint32>(packed.constData());
    if(size > static_cast<quint64>(packed.size() - HEADER_SIZE))
    {
        ThrowDamaged();
    }
    std::vector<quint8> data = NBlockUnpacker::Unpack(METHODS[inode.method], { reinterpret_cast<const quint8*>(packed.constData()) + HEADER_SIZE, size }, blocks * static_cast<size_t>(this->blockSize));
    return data;
}

}
