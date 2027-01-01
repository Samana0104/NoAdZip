#include "NExtLayout.h"

#include <QUuid>

#include "NArchiveError.h"
#include "NTimeEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 ROOT_INODE = 2;
constexpr quint32 FIRST_FREE_INODE = 11;
constexpr quint32 DESCRIPTOR_SIZE = 32;
constexpr quint64 SECTOR_SIZE = 512;
constexpr size_t DIRECT_PLACES = 12;
constexpr int MAX_LEVEL = 3;
constexpr quint32 MODE_FOLDER = 040755;
constexpr quint32 MODE_PROGRAM = 0100755;
constexpr quint32 MODE_FILE = 0100644;
constexpr quint32 MODE_LINK = 0120777;

[[nodiscard]] quint32 GetInodeNumber(const NPackNode& node)
{
    return node.parent ? FIRST_FREE_INODE + static_cast<quint32>(node.index) - 1 : ROOT_INODE;
}

template <typename TNumber>
[[nodiscard]] constexpr TNumber DivideUp(TNumber value, TNumber unit)
{
    return (value + unit - 1) / unit;
}

}

NExtLayout::NExtLayout(const QList<NPackItem>& items, quint64 size)
    : tree(items)
    , id(QUuid::createUuid().toRfc4122())
    , inodes(tree.GetNodes().size())
{
    MakeFolders();
    SetGroups(size);
    // Goes through all blocks once to learn their numbers, which come before the files.
    for(NInode& inode : this->inodes)
    {
        AddBlocks(inode, {});
    }
    this->usedEnd = this->nextBlock;
    this->nextBlock = 0;
}

void NExtLayout::MakeFolders()
{
    constexpr quint8 KIND_FILE = 1;
    constexpr quint8 KIND_FOLDER = 2;
    constexpr quint8 KIND_LINK = 7;
    constexpr qsizetype MAX_NAME_SIZE = 255;
    constexpr size_t ENTRY_HEADER_SIZE = 8;
    for(const std::unique_ptr<NPackNode>& node : this->tree.GetNodes())
    {
        NInode& inode = this->inodes[node->index];
        if(node->IsDirectory())
        {
            size_t lastEntry = 0;
            std::vector<quint8> bytes;
            // The last entry of each block reaches to its end.
            const auto stretch = [&bytes, &lastEntry]
            {
                const size_t blockEnd = DivideUp<size_t>(bytes.size(), BLOCK_SIZE) * BLOCK_SIZE;
                bytes.resize(blockEnd);
                qToLittleEndian(static_cast<quint16>(blockEnd - lastEntry), bytes.data() + lastEntry + sizeof(quint32));
            };
            const auto addEntry = [&](quint32 number, const QByteArray& name, quint8 kind)
            {
                const size_t entrySize = DivideUp<size_t>(ENTRY_HEADER_SIZE + static_cast<size_t>(name.size()), 4) * 4;
                if(name.size() > MAX_NAME_SIZE)
                {
                    ThrowUnsupported(QString::fromUtf8(name));
                }
                if(!bytes.empty() && bytes.size() % BLOCK_SIZE != 0 && bytes.size() % BLOCK_SIZE + entrySize > BLOCK_SIZE)
                {
                    stretch();
                }
                NByteBuilder entry;
                entry.AddLe(number);
                entry.AddLe(static_cast<quint16>(entrySize));
                entry.AddU8(static_cast<quint8>(name.size()));
                entry.AddU8(kind);
                entry.AddBytes(name);
                entry.Pad(4);
                lastEntry = bytes.size();
                bytes.insert(bytes.end(), entry.GetBytes().begin(), entry.GetBytes().end());
            };
            addEntry(GetInodeNumber(*node), QByteArrayLiteral("."), KIND_FOLDER);
            addEntry(GetInodeNumber(node->parent ? *node->parent : *node), QByteArrayLiteral(".."), KIND_FOLDER);
            for(const NPackNode* child : node->children)
            {
                const quint8 kind = child->IsDirectory() ? KIND_FOLDER : child->item->IsLink() ? KIND_LINK
                                                                                               : KIND_FILE;
                addEntry(GetInodeNumber(*child), child->name.toUtf8(), kind);
            }
            stretch();
            inode.data = QByteArray(bytes);
            inode.size = bytes.size();
        }
        else if(node->item->IsLink())
        {
            inode.data = node->item->linkTarget.toUtf8();
            inode.size = static_cast<quint64>(inode.data.size());
            if(inode.size >= BLOCK_SIZE)
            {
                ThrowUnsupported(node->item->path);
            }
        }
        else
        {
            inode.size = node->item->size;
        }
    }
}

bool NExtLayout::HasSuperblock(quint32 group)
{
    const auto isPower = [group](quint32 base)
    {
        quint64 power = base;
        while(power < group)
        {
            power *= base;
        }
        return power == group;
    };
    return group <= 1 || isPower(3) || isPower(5) || isPower(7);
}

quint32 NExtLayout::GetHeaderSize(quint32 group) const
{
    constexpr quint32 BITMAPS = 2;
    return (HasSuperblock(group) ? 1 + this->descriptorBlocks : 0) + BITMAPS + this->groupInodes / (BLOCK_SIZE / INODE_SIZE);
}

quint32 NExtLayout::GetGroupSize(quint32 group) const
{
    return std::min(GROUP_BLOCKS, this->blockCount - group * GROUP_BLOCKS);
}

void NExtLayout::SetGroups(quint64 size)
{
    constexpr quint64 MIN_FREE_BLOCKS = 16;
    constexpr quint64 FREE_SHARE = 32; // one of so many blocks stays free
    constexpr quint32 MIN_GROUP_SIZE = 64;
    constexpr quint32 INODES_PER_BLOCK = BLOCK_SIZE / INODE_SIZE;
    constexpr quint64 MAX_BLOCKS = 0xFFFF0000;
    quint64 needed = 0;
    for(const NInode& inode : this->inodes)
    {
        // The block numbers need less than one more block for each thousand, and one for each level.
        const quint64 blocks = DivideUp<quint64>(inode.size, BLOCK_SIZE);
        needed += blocks + DivideUp<quint64>(blocks, POINTERS - 1) + (blocks > DIRECT_PLACES ? MAX_LEVEL : 0);
    }
    const quint64 inodeCount = FIRST_FREE_INODE + this->inodes.size();
    quint64 total = std::max(needed + needed / FREE_SHARE + MIN_FREE_BLOCKS, size / BLOCK_SIZE);
    bool hasRoom = false;
    while(!hasRoom)
    {
        if(total > MAX_BLOCKS)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        this->groupCount = static_cast<quint32>(DivideUp<quint64>(total, GROUP_BLOCKS));
        this->descriptorBlocks = DivideUp(this->groupCount * DESCRIPTOR_SIZE, BLOCK_SIZE);
        this->groupInodes = static_cast<quint32>(DivideUp<quint64>(DivideUp<quint64>(inodeCount, this->groupCount), INODES_PER_BLOCK)) * INODES_PER_BLOCK;
        // Disks with much room get inodes for more files.
        constexpr quint64 BLOCKS_PER_INODE = 16;
        this->groupInodes = std::max(this->groupInodes, static_cast<quint32>(DivideUp<quint64>(total / BLOCKS_PER_INODE / this->groupCount, INODES_PER_BLOCK)) * INODES_PER_BLOCK);
        this->blockCount = static_cast<quint32>(total);
        quint64 headers = 0;
        for(quint32 group = 0; group < this->groupCount; group++)
        {
            headers += GetHeaderSize(group);
        }
        const quint32 lastSize = GetGroupSize(this->groupCount - 1);
        if(this->groupInodes > GROUP_BLOCKS)
        {
            total = this->groupCount * quint64{ GROUP_BLOCKS } + GROUP_BLOCKS; // more groups for all the files
        }
        else if(lastSize < GetHeaderSize(this->groupCount - 1) + MIN_GROUP_SIZE)
        {
            total += GetHeaderSize(this->groupCount - 1) + MIN_GROUP_SIZE - lastSize;
        }
        else if(total < needed + headers + MIN_FREE_BLOCKS)
        {
            total = needed + needed / FREE_SHARE + headers + MIN_FREE_BLOCKS;
        }
        else
        {
            hasRoom = true;
        }
    }
}

quint32 NExtLayout::Allocate()
{
    const quint32 group = this->nextBlock / GROUP_BLOCKS;
    this->nextBlock = std::max(this->nextBlock, group * GROUP_BLOCKS + GetHeaderSize(group));
    if(this->nextBlock >= this->blockCount)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    const quint32 block = this->nextBlock;
    this->nextBlock++;
    return block;
}

quint32 NExtLayout::AddTree(int level, quint64& left, const NUseBlock& use)
{
    quint32 block = 0;
    if(level == 0)
    {
        block = Allocate();
        left--;
        if(use)
        {
            use(block, true, {});
        }
        return block;
    }
    // The block with the numbers comes after the blocks that it lists.
    std::vector<quint32> numbers;
    while(left > 0 && numbers.size() < POINTERS)
    {
        numbers.push_back(AddTree(level - 1, left, use));
    }
    block = Allocate();
    if(use)
    {
        use(block, false, numbers);
    }
    return block;
}

void NExtLayout::AddBlocks(NInode& inode, const NUseBlock& use)
{
    const quint32 start = this->nextBlock;
    quint64 left = DivideUp<quint64>(inode.size, BLOCK_SIZE);
    // Short links have their target in the inode.
    const bool isInside = !inode.data.isEmpty() && inode.data.size() < static_cast<qsizetype>(PLACES * sizeof(quint32));
    if(isInside)
    {
        std::array<quint8, PLACES * sizeof(quint32)> target{};
        std::ranges::copy(inode.data, target.begin());
        for(size_t place = 0; place < PLACES; place++)
        {
            inode.places[place] = qFromLittleEndian<quint32>(target.data() + place * sizeof(quint32));
        }
        return;
    }
    quint32 count = 0;
    const NUseBlock countBlock = [&count, &use](quint32 block, bool isData, const std::vector<quint32>& numbers)
    {
        count++;
        if(use)
        {
            use(block, isData, numbers);
        }
    };
    for(size_t place = 0; place < PLACES && left > 0; place++)
    {
        const int level = place < DIRECT_PLACES ? 0 : static_cast<int>(place - DIRECT_PLACES) + 1;
        inode.places[place] = AddTree(level, left, countBlock);
    }
    if(left > 0 || this->nextBlock < start)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    inode.blockCount = count;
}

quint32 NExtLayout::GetUsedBlocks(quint32 group) const
{
    const quint32 start = group * GROUP_BLOCKS;
    const quint32 end = this->usedEnd > start ? std::min(this->usedEnd - start, GetGroupSize(group)) : 0;
    return std::max(end, GetHeaderSize(group));
}

std::vector<quint8> NExtLayout::MakeBitmap(quint32 usedBits, quint32 validBits) const
{
    std::vector<quint8> bitmap(BLOCK_SIZE);
    for(quint32 bit = 0; bit < BLOCK_SIZE * 8; bit++)
    {
        // Bits that stand for nothing count as used.
        if(bit < usedBits || bit >= validBits)
        {
            bitmap[bit / 8] |= static_cast<quint8>(1U << bit % 8);
        }
    }
    return bitmap;
}

std::vector<quint8> NExtLayout::MakeSuperblock(quint32 group) const
{
    constexpr quint16 MAGIC = 0xEF53;
    constexpr quint32 HAS_FILE_KINDS = 0x02;
    constexpr quint32 HAS_FEW_SUPERBLOCKS = 0x01;
    constexpr quint32 HAS_LARGE_FILES = 0x02;
    constexpr quint32 BLOCK_SIZE_CODE = 2;
    constexpr quint16 NEVER = 0xFFFF;
    constexpr size_t BOOT_SIZE = 1024;
    quint64 freeBlocks = 0;
    for(quint32 index = 0; index < this->groupCount; index++)
    {
        freeBlocks += GetGroupSize(index) - GetUsedBlocks(index);
    }
    const quint32 usedInodes = FIRST_FREE_INODE - 1 + static_cast<quint32>(this->inodes.size()) - 1;
    const quint32 now = static_cast<quint32>(QDateTime::currentSecsSinceEpoch());
    NByteBuilder block;
    block.AddBytes(QByteArray(group == 0 ? BOOT_SIZE : 0, '\0'));
    block.AddLe(this->groupInodes * this->groupCount);
    block.AddLe(this->blockCount);
    block.AddLe(quint32{ 0 }); // kept for the administrator
    block.AddLe(static_cast<quint32>(freeBlocks));
    block.AddLe(this->groupInodes * this->groupCount - usedInodes);
    block.AddLe(quint32{ 0 }); // the block that holds this
    block.AddLe(BLOCK_SIZE_CODE);
    block.AddLe(BLOCK_SIZE_CODE);
    block.AddLe(GROUP_BLOCKS);
    block.AddLe(GROUP_BLOCKS);
    block.AddLe(this->groupInodes);
    block.AddLe(quint32{ 0 }); // never mounted
    block.AddLe(now);
    block.AddLe(quint16{ 0 });
    block.AddLe(NEVER);
    block.AddLe(MAGIC);
    block.AddLe(quint16{ 1 }); // clean
    block.AddLe(quint16{ 1 }); // goes on after errors
    block.AddLe(quint16{ 0 });
    block.AddLe(now);
    block.AddLe(quint32{ 0 });
    block.AddLe(quint32{ 0 }); // Linux
    block.AddLe(quint32{ 1 }); // with the fields from here on
    block.AddLe(quint32{ 0 });
    block.AddLe(FIRST_FREE_INODE);
    block.AddLe(static_cast<quint16>(INODE_SIZE));
    block.AddLe(static_cast<quint16>(group));
    block.AddLe(quint32{ 0 });
    block.AddLe(HAS_FILE_KINDS);
    block.AddLe(HAS_FEW_SUPERBLOCKS | HAS_LARGE_FILES);
    block.AddBytes(this->id);
    block.Pad(BLOCK_SIZE);
    const std::vector<quint8> bytes = block.GetBytes();
    return bytes;
}

std::vector<quint8> NExtLayout::MakeDescriptors() const
{
    constexpr size_t RESERVED_SIZE = 14;
    NByteBuilder table;
    for(quint32 group = 0; group < this->groupCount; group++)
    {
        const quint32 bitmap = group * GROUP_BLOCKS + (HasSuperblock(group) ? 1 + this->descriptorBlocks : 0);
        const quint32 firstInode = group * this->groupInodes + 1;
        const quint32 usedInodes = FIRST_FREE_INODE - 1 + static_cast<quint32>(this->inodes.size()) - 1;
        const quint32 usedHere = usedInodes < firstInode ? 0 : std::min(usedInodes - firstInode + 1, this->groupInodes);
        const auto folders = std::ranges::count_if(this->tree.GetNodes(), [this, group](const std::unique_ptr<NPackNode>& node)
                                                   {
                                                       return node->IsDirectory() && (GetInodeNumber(*node) - 1) / this->groupInodes == group;
                                                   });
        table.AddLe(bitmap);
        table.AddLe(bitmap + 1);
        table.AddLe(bitmap + 2);
        table.AddLe(static_cast<quint16>(GetGroupSize(group) - GetUsedBlocks(group)));
        table.AddLe(static_cast<quint16>(this->groupInodes - usedHere));
        table.AddLe(static_cast<quint16>(folders));
        table.AddBytes(QByteArray(RESERVED_SIZE, '\0'));
    }
    table.Pad(BLOCK_SIZE);
    const std::vector<quint8> bytes = table.GetBytes();
    return bytes;
}

void NExtLayout::AddInode(NByteBuilder& table, quint32 number) const
{
    constexpr quint16 EXTRA_SIZE = 32; // the fields behind the first 128 bytes
    constexpr size_t RESERVED_SIZE = 16;
    const size_t start = table.GetBytes().size();
    const size_t index = number == ROOT_INODE ? 0 : number - FIRST_FREE_INODE + 1;
    const bool isUsed = number == ROOT_INODE || (number >= FIRST_FREE_INODE && index < this->inodes.size());
    if(isUsed)
    {
        const NPackNode& node = *this->tree.GetNodes()[index];
        const NInode& inode = this->inodes[index];
        const bool isFolder = node.IsDirectory();
        const quint32 mode = isFolder ? MODE_FOLDER : node.item->IsLink()   ? MODE_LINK
                                                  : node.item->isExecutable ? MODE_PROGRAM
                                                                            : MODE_FILE;
        // A folder is linked from its parent, from itself, and from the folders in it.
        const auto links = isFolder ? 2 + std::ranges::count_if(node.children, &NPackNode::IsDirectory) : 1;
        const qint64 modified = node.item ? NTimeEncoder::ToUnix(node.item->modified) : QDateTime::currentSecsSinceEpoch();
        const quint32 time = static_cast<quint32>(std::clamp<qint64>(modified, 0, std::numeric_limits<qint32>::max()));
        if(links > std::numeric_limits<quint16>::max())
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        table.AddLe(static_cast<quint16>(mode));
        table.AddLe(quint16{ 0 });
        table.AddLe(static_cast<quint32>(inode.size));
        table.AddLe(time);
        table.AddLe(time);
        table.AddLe(time);
        table.AddLe(quint32{ 0 });
        table.AddLe(quint16{ 0 });
        table.AddLe(static_cast<quint16>(links));
        table.AddLe(inode.blockCount * static_cast<quint32>(BLOCK_SIZE / SECTOR_SIZE));
        table.AddLe(quint32{ 0 });
        table.AddLe(quint32{ 0 });
        for(const quint32 place : inode.places)
        {
            table.AddLe(place);
        }
        table.AddLe(quint32{ 0 });
        table.AddLe(quint32{ 0 });
        table.AddLe(isFolder ? quint32{ 0 } : static_cast<quint32>(inode.size >> 32));
        table.AddBytes(QByteArray(RESERVED_SIZE, '\0'));
        table.AddLe(EXTRA_SIZE);
    }
    table.AddBytes(QByteArray(static_cast<qsizetype>(start + INODE_SIZE - table.GetBytes().size()), '\0'));
}

std::vector<quint8> NExtLayout::MakeHeaderBlock(quint32 group, quint32 index) const
{
    constexpr quint32 INODES_PER_BLOCK = BLOCK_SIZE / INODE_SIZE;
    std::vector<quint8> block;
    const quint32 tableStart = HasSuperblock(group) ? 1 + this->descriptorBlocks : 0;
    if(index < tableStart)
    {
        if(index == 0)
        {
            block = MakeSuperblock(group);
        }
        else
        {
            const std::vector<quint8> table = MakeDescriptors();
            const auto start = table.begin() + static_cast<ptrdiff_t>(index - 1) * BLOCK_SIZE;
            block.assign(start, start + BLOCK_SIZE);
        }
    }
    else if(index == tableStart)
    {
        block = MakeBitmap(GetUsedBlocks(group), GetGroupSize(group));
    }
    else if(index == tableStart + 1)
    {
        const quint32 usedInodes = FIRST_FREE_INODE - 1 + static_cast<quint32>(this->inodes.size()) - 1;
        const quint32 before = group * this->groupInodes;
        block = MakeBitmap(usedInodes > before ? usedInodes - before : 0, this->groupInodes);
    }
    else
    {
        NByteBuilder table;
        const quint32 first = group * this->groupInodes + (index - tableStart - 2) * INODES_PER_BLOCK + 1;
        for(quint32 number = first; number < first + INODES_PER_BLOCK; number++)
        {
            AddInode(table, number);
        }
        block = table.GetBytes();
    }
    return block;
}

void NExtLayout::WriteUntil(quint32 block, NByteSink& sink)
{
    const std::vector<quint8> empty(BLOCK_SIZE);
    while(this->writtenBlocks < block)
    {
        const quint32 group = this->writtenBlocks / GROUP_BLOCKS;
        const quint32 index = this->writtenBlocks % GROUP_BLOCKS;
        sink.Write(index < GetHeaderSize(group) ? MakeHeaderBlock(group, index) : empty);
        this->writtenBlocks++;
    }
}

void NExtLayout::Write(const NPackInput& input, NByteSink& sink)
{
    this->nextBlock = 0;
    this->writtenBlocks = 0;
    for(const std::unique_ptr<NPackNode>& node : this->tree.GetNodes())
    {
        NInode& inode = this->inodes[node->index];
        const bool isFile = !node->IsDirectory() && !node->item->IsLink();
        const NSourcePtr source = isFile ? input.Open(*node->item) : nullptr;
        qsizetype pos = 0;
        AddBlocks(inode, [&](quint32 block, bool isData, const std::vector<quint32>& numbers)
                  {
                      WriteUntil(block, sink);
                      NByteBuilder content;
                      if(!isData)
                      {
                          for(const quint32 number : numbers)
                          {
                              content.AddLe(number);
                          }
                      }
                      else if(source)
                      {
                          std::vector<quint8> data(BLOCK_SIZE);
                          data.resize(source->ReadFully(data.data(), data.size()));
                          input.GetMonitor().Advance(data.size());
                          content.AddBytes(data);
                      }
                      else
                      {
                          content.AddBytes(inode.data.mid(pos, BLOCK_SIZE));
                          pos += BLOCK_SIZE;
                      }
                      content.Pad(BLOCK_SIZE);
                      sink.Write(content.GetBytes());
                      this->writtenBlocks++;
                  });
    }
    WriteUntil(this->blockCount, sink);
}

}
