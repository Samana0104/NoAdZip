#include "NFlashTree.h"

#include "NArchiveError.h"
#include "NChecksum.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 FANOUT = 4;
constexpr unsigned TYPE_BITS = 4;
constexpr unsigned SUM_BITS = 16;
constexpr unsigned SPACE_SHIFT = 3; // space comes in steps of 8 bytes
constexpr quint32 LEAF_TYPE = 0;
constexpr quint32 NODE_TYPE = 1;
constexpr quint32 TABLE_TYPE = 2;
constexpr quint32 SAVED_TYPE = 3;
constexpr quint8 EMPTY = 0xFF;

[[nodiscard]] constexpr quint32 DivideUp(quint32 value, quint32 unit)
{
    return (value + unit - 1) / unit;
}

[[nodiscard]] constexpr size_t ToBytes(size_t bits)
{
    return (bits + 7) / 8;
}

// The number of a node: a 1 for the root, and then the way down to the node. The last step is in front.
[[nodiscard]] constexpr quint32 GetNumber(int depth, quint32 column)
{
    quint32 number = 1;
    for(int step = 0; step < depth; step++)
    {
        number = number * FANOUT + column % FANOUT;
        column /= FANOUT;
    }
    return number;
}

}

// Starts with the lowest bit. The sum comes first, and covers the rest.
class NFlashTree::NBitWriter final
{
public:
    explicit NBitWriter(size_t size)
        : bytes(size)
    {
    }

    void Write(quint32 value, unsigned count)
    {
        for(unsigned bit = 0; bit < count; bit++)
        {
            this->bytes[this->position / 8] |= static_cast<quint8>(((value >> bit) & 1) << (this->position % 8));
            this->position++;
        }
    }

    [[nodiscard]] std::vector<quint8> Finish()
    {
        constexpr quint16 START = 0xFFFF;
        constexpr size_t SUM_SIZE = SUM_BITS / 8;
        qToLittleEndian(NCrc16Checksum::Calculate(START, this->bytes.data() + SUM_SIZE, this->bytes.size() - SUM_SIZE), this->bytes.data());
        return std::move(this->bytes);
    }

private:
    std::vector<quint8> bytes;
    size_t position = SUM_BITS;
};

NFlashTree::NFlashTree(const NGeometry& newGeometry)
    : geometry(newGeometry)
{
    constexpr int MAX_STEPS = 64;
    constexpr quint64 SPARE = 4; // changed parts are written again somewhere else
    SetSizes(false);
    if(this->totalSize > this->geometry.blockSize)
    {
        SetSizes(true);
    }
    // More blocks make the numbers in the tree larger.
    for(int step = 0; step < MAX_STEPS; step++)
    {
        const quint64 needed = (this->totalSize * SPARE + this->geometry.blockSize - 1) / this->geometry.blockSize;
        if(needed <= this->blockCount)
        {
            break;
        }
        this->blockCount = static_cast<quint32>(needed);
        SetSizes(this->isLarge);
    }
    if(this->tableSize > this->geometry.blockSize)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
}

void NFlashTree::SetSizes(bool newIsLarge)
{
    const quint32 blockSize = this->geometry.blockSize;
    this->isLarge = newIsLarge;
    const quint32 maxLeaves = DivideUp(this->geometry.maxDataBlocks, FANOUT);
    this->height = 1;
    for(quint32 count = FANOUT; count < maxLeaves; count *= FANOUT)
    {
        this->height++;
    }
    const quint32 leafCount = DivideUp(this->geometry.dataBlocks, FANOUT);
    quint64 nodeCount = 0;
    quint32 levelCount = leafCount;
    for(int level = 0; level < this->height; level++)
    {
        levelCount = DivideUp(levelCount, FANOUT);
        nodeCount += levelCount;
    }
    this->spaceBits = static_cast<unsigned>(std::bit_width(blockSize)) - SPACE_SHIFT;
    this->blockBits = static_cast<unsigned>(std::bit_width(this->blockCount));
    this->offsetBits = static_cast<unsigned>(std::bit_width(blockSize - 1));
    this->sizeBits = static_cast<unsigned>(std::bit_width(blockSize));
    this->countBits = static_cast<unsigned>(std::bit_width(DivideUp(this->geometry.maxBlocks, FANOUT) - 1));
    this->numberBits = static_cast<unsigned>(std::bit_width(this->geometry.maxBlocks - 1));
    constexpr size_t HEADER_BITS = SUM_BITS + TYPE_BITS;
    const size_t numberSize = this->isLarge ? this->countBits : 0;
    this->leafSize = ToBytes(HEADER_BITS + numberSize + (this->spaceBits * size_t{ 2 } + 1) * FANOUT);
    this->nodeSize = ToBytes(HEADER_BITS + numberSize + size_t{ this->blockBits + this->offsetBits } * FANOUT);
    this->tableSize = ToBytes(HEADER_BITS + size_t{ this->blockCount } * this->sizeBits * 2);
    this->savedSize = this->isLarge ? ToBytes(HEADER_BITS + size_t{ this->numberBits } * SAVED_COUNT) : 0;
    this->totalSize = leafCount * this->leafSize + nodeCount * this->nodeSize + this->tableSize + this->savedSize;
}

quint32 NFlashTree::GetBlockCount() const
{
    return this->blockCount;
}

bool NFlashTree::IsLarge() const
{
    return this->isLarge;
}

void NFlashTree::Build(std::span<const NSpace> spaces, quint32 dataStart, quint32 blockCount)
{
    this->blockCount = blockCount;
    this->geometry.dataBlocks = static_cast<quint32>(spaces.size());
    SetSizes(this->isLarge);
    std::vector<NPlace> places;
    for(size_t start = 0; start < spaces.size(); start += FANOUT)
    {
        NBitWriter leaf(this->leafSize);
        leaf.Write(LEAF_TYPE, TYPE_BITS);
        if(this->isLarge)
        {
            leaf.Write(static_cast<quint32>(start / FANOUT), this->countBits);
        }
        for(size_t index = start; index < start + FANOUT; index++)
        {
            // What is behind the end counts as empty.
            const NSpace space = index < spaces.size() ? spaces[index] : NSpace{ this->geometry.blockSize, 0, false };
            leaf.Write(space.free >> SPACE_SHIFT, this->spaceBits);
            leaf.Write(space.dirty >> SPACE_SHIFT, this->spaceBits);
            leaf.Write(space.isIndex ? 1 : 0, 1);
        }
        places.push_back(AddNode(leaf.Finish()));
    }
    for(int level = 0; level < this->height; level++)
    {
        std::vector<NPlace> parents;
        for(size_t start = 0; start < places.size(); start += FANOUT)
        {
            NBitWriter node(this->nodeSize);
            node.Write(NODE_TYPE, TYPE_BITS);
            if(this->isLarge)
            {
                node.Write(GetNumber(this->height - level - 1, static_cast<quint32>(start / FANOUT)), this->countBits);
            }
            for(size_t index = start; index < start + FANOUT; index++)
            {
                const bool isUsed = index < places.size();
                node.Write(isUsed ? places[index].block - this->geometry.firstBlock : this->blockCount, this->blockBits);
                node.Write(isUsed ? places[index].offset : 0, this->offsetBits);
            }
            parents.push_back(AddNode(node.Finish()));
        }
        places = std::move(parents);
    }
    this->root = places.front();
    if(this->isLarge)
    {
        NBitWriter list(this->savedSize);
        list.Write(SAVED_TYPE, TYPE_BITS);
        for(quint32 index = 0; index < SAVED_COUNT; index++)
        {
            list.Write(dataStart + std::min(index, static_cast<quint32>(spaces.size()) - 1), this->numberBits);
        }
        this->saved = AddNode(list.Finish());
    }
    // The table describes also the block that it is in.
    this->table = AddNode(std::vector<quint8>(this->tableSize));
    const size_t tableStart = this->bytes.size() - this->tableSize;
    EndBlock();
    this->blockStates.resize(this->blockCount, { this->geometry.blockSize, 0 });
    NBitWriter list(this->tableSize);
    list.Write(TABLE_TYPE, TYPE_BITS);
    for(const auto& [free, dirty] : this->blockStates)
    {
        list.Write(free, this->sizeBits);
        list.Write(dirty, this->sizeBits);
    }
    std::ranges::copy(list.Finish(), this->bytes.begin() + static_cast<ptrdiff_t>(tableStart));
    this->bytes.resize(size_t{ this->blockCount } * this->geometry.blockSize, EMPTY);
}

NFlashTree::NPlace NFlashTree::AddNode(std::vector<quint8> node)
{
    const quint32 blockSize = this->geometry.blockSize;
    const bool isFull = this->bytes.size() / blockSize > this->blockStates.size();
    if(isFull || this->bytes.size() % blockSize + node.size() > blockSize)
    {
        EndBlock();
    }
    const NPlace place{ this->geometry.firstBlock + static_cast<quint32>(this->bytes.size() / blockSize), static_cast<quint32>(this->bytes.size() % blockSize) };
    this->bytes.insert(this->bytes.end(), node.begin(), node.end());
    return place;
}

void NFlashTree::EndBlock()
{
    const quint32 blockSize = this->geometry.blockSize;
    const quint32 used = static_cast<quint32>((this->bytes.size() - 1) % blockSize) + 1;
    const quint32 written = DivideUp(used, this->geometry.pageSize) * this->geometry.pageSize;
    this->blockStates.emplace_back(blockSize - written, written - used);
    this->end = { this->geometry.firstBlock + static_cast<quint32>(this->blockStates.size()) - 1, written };
    this->bytes.resize(this->blockStates.size() * size_t{ blockSize }, EMPTY);
}

const std::vector<quint8>& NFlashTree::GetBytes() const
{
    return this->bytes;
}

NFlashTree::NPlace NFlashTree::GetRoot() const
{
    return this->root;
}

NFlashTree::NPlace NFlashTree::GetEnd() const
{
    return this->end;
}

NFlashTree::NPlace NFlashTree::GetTable() const
{
    return this->table;
}

NFlashTree::NPlace NFlashTree::GetSaved() const
{
    return this->saved;
}

}
