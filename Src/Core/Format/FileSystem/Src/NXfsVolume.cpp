#include "NXfsVolume.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NMemorySource.h"
#include "NNameDecoder.h"
#include "NUnixMode.h"

namespace NoAdZip
{

namespace
{

constexpr quint8 LOCAL = 1;
constexpr quint8 EXTENTS = 2;
constexpr quint8 TREE = 3;
constexpr quint64 EXTENT_SIZE = 16;
constexpr size_t MAX_EXTENTS = 20'000'000;
constexpr quint64 MAX_DIRECTORY_SIZE = 1ULL << 32;
constexpr quint64 LINK_HEADER_SIZE = 56; // in version 5
constexpr quint64 MAX_LINK_SIZE = 4096;

}

NXfsVolume::NXfsVolume(NFileReaderPtr newFile)
    : file(std::move(newFile))
{
    constexpr quint64 HEADER_SIZE = 512;
    constexpr quint16 VERSION_MASK = 15;
    constexpr quint32 HAS_TYPES_4 = 0x200;
    constexpr quint32 HAS_TYPES_5 = 1;
    constexpr quint32 KNOWN_FEATURES = 0x7FF; // only a few of them change how files are read
    constexpr unsigned MIN_BLOCK_SHIFT = 9;
    constexpr unsigned MAX_BLOCK_SHIFT = 16;
    constexpr unsigned MIN_INODE_SHIFT = 8;
    NByteParser header(this->file->ReadBlock(0, HEADER_SIZE));
    header.Seek(4);
    this->blockSize = header.ReadBe32();
    this->blockCount = header.ReadBe64();
    header.Seek(56);
    this->root = header.ReadBe64();
    header.Seek(84);
    this->groupBlocks = header.ReadBe32();
    this->groupCount = header.ReadBe32();
    header.Seek(100);
    const quint16 version = header.ReadBe16() & VERSION_MASK;
    header.Seek(104);
    this->inodeSize = header.ReadBe16();
    header.Seek(120);
    const unsigned blockShift = header.ReadU8();
    header.Skip(1);
    const unsigned inodeSizeShift = header.ReadU8();
    this->inodeShift = header.ReadU8();
    this->groupShift = header.ReadU8();
    header.Seek(192);
    const unsigned directoryShift = header.ReadU8();
    header.Seek(200);
    const quint32 features2 = header.ReadBe32();
    header.Seek(216);
    const quint32 features = header.ReadBe32();
    this->isVersion5 = version == 5;
    this->hasFileTypes = this->isVersion5 ? (features & HAS_TYPES_5) != 0 : (features2 & HAS_TYPES_4) != 0;
    const bool isValid = blockShift >= MIN_BLOCK_SHIFT && blockShift <= MAX_BLOCK_SHIFT && this->blockSize == 1ULL << blockShift && blockShift + directoryShift <= MAX_BLOCK_SHIFT && inodeSizeShift >= MIN_INODE_SHIFT && inodeSizeShift <= blockShift && this->inodeSize == 1ULL << inodeSizeShift && this->inodeShift + inodeSizeShift == blockShift && this->groupShift < 32 && this->groupBlocks > 0 && this->groupBlocks <= 1ULL << this->groupShift && this->groupCount > 0;
    if(!isValid)
    {
        ThrowDamaged();
    }
    if((version != 4 && version != 5) || (this->isVersion5 && (features & ~KNOWN_FEATURES) != 0))
    {
        ThrowUnsupported(QStringLiteral("XFS"));
    }
    this->directoryBlockSize = this->blockSize << directoryShift;
}

bool NXfsVolume::IsMatch(const NFileReader& file)
{
    const bool isMatch = file.Peek(0, 4) == QByteArrayLiteral("XFSB");
    return isMatch;
}

quint64 NXfsVolume::GetRoot() const
{
    return this->root;
}

std::optional<NVolume::NNode> NXfsVolume::ReadNode(quint64 id)
{
    const NInode inode = ReadInode(id);
    std::optional<NNode> node = MakeNode(inode.mode, inode.size, inode.seconds, inode.linkCount);
    if(node && node->entry.isLinkData && inode.format == LOCAL)
    {
        node->entry.linkTarget = NNameDecoder::Decode(inode.fork.left(static_cast<qsizetype>(inode.size)));
        node->entry.isLinkData = false;
        node->entry.size = 0;
        node->hasData = false;
    }
    return node;
}

std::vector<NVolume::NName> NXfsVolume::ReadNames(quint64 id)
{
    constexpr quint64 LEAF_POSITION = 32ULL << 30; // indexes come after the names
    const NInode inode = ReadInode(id);
    std::vector<NName> names;
    if(inode.format == LOCAL)
    {
        AddShortNames(names, inode);
        return names;
    }
    if(inode.size > MAX_DIRECTORY_SIZE)
    {
        ThrowDamaged();
    }
    // A block of a directory can be in several pieces.
    QByteArray block;
    for(const NExtentItem& extent : ReadExtents(inode))
    {
        if(extent.position >= LEAF_POSITION)
        {
            break;
        }
        for(quint64 pos = 0; pos < extent.size; pos += this->blockSize)
        {
            block += this->file->ReadBlock(extent.offset + pos, this->blockSize);
            if(static_cast<quint64>(block.size()) == this->directoryBlockSize)
            {
                AddBlockNames(names, block);
                block.clear();
            }
        }
    }
    return names;
}

NSourcePtr NXfsVolume::OpenData(quint64 id) const
{
    const NInode inode = ReadInode(id);
    NSourcePtr source;
    if(inode.format == LOCAL)
    {
        source = std::make_unique<NMemorySource>(inode.fork.left(static_cast<qsizetype>(inode.size)));
        return source;
    }
    if(inode.isOnOtherDisk)
    {
        ThrowUnsupported(QStringLiteral("XFS realtime"));
    }
    const std::vector<NExtentItem> extents = ReadExtents(inode);
    if(NUnixMode(inode.mode).IsSymLink() && this->isVersion5)
    {
        // Each block of the target has its own header.
        QByteArray target;
        for(const NExtentItem& extent : extents)
        {
            for(quint64 pos = 0; pos < extent.size && target.size() < static_cast<qsizetype>(MAX_LINK_SIZE); pos += this->blockSize)
            {
                target += this->file->ReadBlock(extent.offset + pos, this->blockSize).sliced(LINK_HEADER_SIZE);
            }
        }
        source = std::make_unique<NMemorySource>(target.left(static_cast<qsizetype>(inode.size)));
        return source;
    }
    std::vector<NDataRun> runs;
    quint64 position = 0;
    for(const NExtentItem& extent : extents)
    {
        if(extent.position < position)
        {
            ThrowDamaged();
        }
        if(extent.position >= inode.size)
        {
            break;
        }
        runs.push_back({ std::nullopt, extent.position - position });
        runs.push_back({ extent.isWritten ? std::optional(extent.offset) : std::nullopt, extent.size });
        position = extent.position + extent.size;
    }
    runs.push_back({ std::nullopt, inode.size > position ? inode.size - position : 0 });
    source = std::make_unique<NRunSource>(this->file, std::move(runs));
    return source;
}

NXfsVolume::NInode NXfsVolume::ReadInode(quint64 number) const
{
    constexpr quint16 MAGIC = 0x494E; // "IN"
    constexpr quint64 OLD_HEADER_SIZE = 100;
    constexpr quint64 HEADER_SIZE = 176;
    constexpr quint64 FLAGS_2_OFFSET = 120;
    constexpr quint64 HAS_LARGE_TIME = 8;
    constexpr quint64 HAS_MANY_EXTENTS = 16;
    constexpr quint16 IS_REALTIME = 1;
    constexpr quint64 NANOSECONDS = 1'000'000'000;
    constexpr qint64 FIRST_SECOND = -(qint64{ 1 } << 31);
    constexpr quint64 FORK_UNIT = 8;
    const quint64 index = number & ((1ULL << this->inodeShift) - 1);
    const quint64 offset = GetOffset(number >> this->inodeShift, 1) + index * this->inodeSize;
    const QByteArray data = this->file->ReadBlock(offset, this->inodeSize);
    NByteParser parser(data);
    if(parser.ReadBe16() != MAGIC)
    {
        ThrowDamaged();
    }
    NInode inode;
    inode.mode = parser.ReadBe16();
    const quint8 version = parser.ReadU8();
    inode.format = parser.ReadU8();
    inode.linkCount = parser.ReadBe16();
    if(version >= 2)
    {
        parser.Seek(16);
        inode.linkCount = parser.ReadBe32();
    }
    parser.Seek(24);
    const quint64 largeCount = parser.ReadBe64();
    parser.Seek(40);
    const quint64 time = parser.ReadBe64();
    parser.Seek(56);
    inode.size = parser.ReadBe64();
    parser.Seek(76);
    inode.extentCount = parser.ReadBe32();
    parser.Seek(82);
    const quint64 attributeOffset = parser.ReadU8() * FORK_UNIT;
    parser.Seek(90);
    inode.isOnOtherDisk = (parser.ReadBe16() & IS_REALTIME) != 0;
    inode.seconds = static_cast<qint32>(time >> 32);
    quint64 headerSize = OLD_HEADER_SIZE;
    if(version >= 3)
    {
        headerSize = HEADER_SIZE;
        parser.Seek(FLAGS_2_OFFSET);
        const quint64 flags = parser.ReadBe64();
        if((flags & HAS_LARGE_TIME) != 0)
        {
            inode.seconds = static_cast<qint64>(time / NANOSECONDS) + FIRST_SECOND;
        }
        if((flags & HAS_MANY_EXTENTS) != 0)
        {
            inode.extentCount = largeCount;
        }
    }
    const quint64 space = this->inodeSize - headerSize;
    const quint64 forkSize = attributeOffset != 0 ? attributeOffset : space;
    if(forkSize > space || (inode.format == LOCAL && inode.size > forkSize))
    {
        ThrowDamaged();
    }
    inode.fork = data.sliced(static_cast<qsizetype>(headerSize), static_cast<qsizetype>(forkSize));
    return inode;
}

std::vector<NXfsVolume::NExtentItem> NXfsVolume::ReadExtents(const NInode& inode) const
{
    constexpr quint64 HEADER_SIZE = 4;
    std::vector<NExtentItem> extents;
    if(inode.format == EXTENTS)
    {
        AddExtents(extents, NByteParser(inode.fork), inode.extentCount);
        return extents;
    }
    if(inode.format != TREE)
    {
        ThrowDamaged();
    }
    NByteParser parser(inode.fork);
    const int level = parser.ReadBe16();
    const quint16 count = parser.ReadBe16();
    const quint64 maxCount = (static_cast<quint64>(inode.fork.size()) - HEADER_SIZE) / (2 * sizeof(quint64));
    if(count > maxCount || level == 0)
    {
        ThrowDamaged();
    }
    parser.Seek(HEADER_SIZE + maxCount * sizeof(quint64));
    for(quint16 index = 0; index < count; index++)
    {
        AddTree(extents, parser.ReadBe64(), level - 1);
    }
    return extents;
}

void NXfsVolume::AddExtents(std::vector<NExtentItem>& extents, NByteParser parser, quint64 count) const
{
    constexpr unsigned COUNT_BITS = 21;
    constexpr unsigned LOW_BLOCK_BITS = 43;
    constexpr unsigned HIGH_BLOCK_BITS = 9;
    if(count > parser.GetLeft() / EXTENT_SIZE || extents.size() + count > MAX_EXTENTS)
    {
        ThrowDamaged();
    }
    for(quint64 index = 0; index < count; index++)
    {
        const quint64 high = parser.ReadBe64();
        const quint64 low = parser.ReadBe64();
        NExtentItem extent;
        extent.isWritten = (high >> 63) == 0;
        extent.position = ((high << 1) >> (HIGH_BLOCK_BITS + 1)) * this->blockSize;
        const quint64 block = ((high & ((1ULL << HIGH_BLOCK_BITS) - 1)) << LOW_BLOCK_BITS) | (low >> COUNT_BITS);
        const quint64 blocks = low & ((1ULL << COUNT_BITS) - 1);
        extent.size = blocks * this->blockSize;
        extent.offset = GetOffset(block, blocks);
        extents.push_back(extent);
    }
}

void NXfsVolume::AddTree(std::vector<NExtentItem>& extents, quint64 block, int level) const
{
    constexpr quint64 OLD_HEADER_SIZE = 24;
    constexpr quint64 HEADER_SIZE = 72;
    NByteParser parser(this->file->ReadBlock(GetOffset(block, 1), this->blockSize));
    const QByteArray magic = parser.ReadBytes(4);
    const int foundLevel = parser.ReadBe16();
    const quint16 count = parser.ReadBe16();
    if((magic != QByteArrayLiteral("BMAP") && magic != QByteArrayLiteral("BMA3")) || foundLevel != level)
    {
        ThrowDamaged();
    }
    const quint64 headerSize = this->isVersion5 ? HEADER_SIZE : OLD_HEADER_SIZE;
    parser.Seek(headerSize);
    if(level == 0)
    {
        AddExtents(extents, parser, count);
        return;
    }
    const quint64 maxCount = (this->blockSize - headerSize) / (2 * sizeof(quint64));
    if(count > maxCount)
    {
        ThrowDamaged();
    }
    parser.Seek(headerSize + maxCount * sizeof(quint64));
    for(quint16 index = 0; index < count; index++)
    {
        AddTree(extents, parser.ReadBe64(), level - 1);
    }
}

quint64 NXfsVolume::GetOffset(quint64 block, quint64 count) const
{
    const quint64 group = block >> this->groupShift;
    const quint64 index = block & ((1ULL << this->groupShift) - 1);
    if(group >= this->groupCount || index >= this->groupBlocks || count > this->groupBlocks - index)
    {
        ThrowDamaged();
    }
    return (group * this->groupBlocks + index) * this->blockSize;
}

void NXfsVolume::AddShortNames(std::vector<NName>& names, const NInode& inode) const
{
    NByteParser parser(inode.fork.left(static_cast<qsizetype>(inode.size)));
    const quint8 count = parser.ReadU8();
    const bool isWide = parser.ReadU8() != 0;
    parser.Skip(isWide ? sizeof(quint64) : sizeof(quint32)); // the parent
    for(quint8 index = 0; index < count; index++)
    {
        const quint8 nameSize = parser.ReadU8();
        parser.Skip(sizeof(quint16));
        const QByteArray name = parser.ReadBytes(nameSize);
        parser.Skip(this->hasFileTypes ? 1 : 0);
        const quint64 id = isWide ? parser.ReadBe64() : parser.ReadBe32();
        names.push_back({ id, NNameDecoder::Decode(name) });
    }
}

void NXfsVolume::AddBlockNames(std::vector<NName>& names, const QByteArray& block) const
{
    constexpr quint64 OLD_HEADER_SIZE = 16;
    constexpr quint64 HEADER_SIZE = 64;
    constexpr quint16 IS_FREE = 0xFFFF;
    constexpr quint64 ALIGNMENT = 8;
    constexpr quint64 INDEX_ITEM_SIZE = 8;
    const QByteArray magic = block.left(4);
    const bool hasIndex = magic == QByteArrayLiteral("XD2B") || magic == QByteArrayLiteral("XDB3");
    if(!hasIndex && magic != QByteArrayLiteral("XD2D") && magic != QByteArrayLiteral("XDD3"))
    {
        ThrowDamaged();
    }
    quint64 end = static_cast<quint64>(block.size());
    if(hasIndex)
    {
        // A directory of one block has its index at the end.
        end -= INDEX_ITEM_SIZE;
        const quint64 indexSize = qFromBigEndian<quint32>(block.constData() + end) * INDEX_ITEM_SIZE;
        if(indexSize > end)
        {
            ThrowDamaged();
        }
        end -= indexSize;
    }
    NByteParser parser(block.left(static_cast<qsizetype>(end)));
    parser.Seek(this->isVersion5 ? HEADER_SIZE : OLD_HEADER_SIZE);
    while(parser.GetLeft() > 0)
    {
        const quint64 start = parser.GetPos();
        if(parser.ReadBe16() == IS_FREE)
        {
            const quint16 size = parser.ReadBe16();
            if(size == 0 || size % ALIGNMENT != 0)
            {
                ThrowDamaged();
            }
            parser.Seek(start + size);
            continue;
        }
        parser.Seek(start);
        const quint64 id = parser.ReadBe64();
        const quint8 nameSize = parser.ReadU8();
        const QByteArray name = parser.ReadBytes(nameSize);
        names.push_back({ id, NNameDecoder::Decode(name) });
        const quint64 size = sizeof(quint64) + 1 + nameSize + (this->hasFileTypes ? 1 : 0) + sizeof(quint16);
        parser.Seek(start + (size + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT);
    }
}

}
