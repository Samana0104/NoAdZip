#include "NNtfsIndex.h"

#include <QtEndian>

#include "NByteBuilder.h"

namespace NoAdZip
{

namespace
{

constexpr size_t SECTOR_SIZE = 512;
constexpr size_t END_SIZE = 16;
constexpr size_t LINK_SIZE = sizeof(quint64);
constexpr size_t LIST_HEADER_SIZE = 16;
constexpr quint16 HAS_CHILD = 1;
constexpr quint16 IS_END = 2;

// Where the entries start, how long they are, and how much room there is, counted from this header
void AddListHeader(NByteBuilder& out, size_t start, size_t size, size_t room, bool hasChildren)
{
    out.AddLe(static_cast<quint32>(start));
    out.AddLe(static_cast<quint32>(start + size));
    out.AddLe(static_cast<quint32>(room));
    out.AddLe(quint32{ hasChildren });
}

}

NNtfsIndex::NNtfsIndex(const std::vector<NEntry>& entries, const NSorting& sorting, size_t maxRootSize)
{
    constexpr size_t ROOT_HEADER_SIZE = 16;
    NLevel level;
    for(const NEntry& entry : entries)
    {
        level.entries.push_back(MakeEntry(entry));
    }
    while(ROOT_HEADER_SIZE + LIST_HEADER_SIZE + GetSize(level) > maxRootSize)
    {
        level = Split(level);
    }
    const std::vector<quint8> list = Join(level);
    NByteBuilder out;
    out.AddLe(sorting.attribute);
    out.AddLe(sorting.rule);
    out.AddLe(static_cast<quint32>(BLOCK_SIZE));
    out.AddLe(quint32{ 1 }); // clusters in a block
    AddListHeader(out, LIST_HEADER_SIZE, list.size(), LIST_HEADER_SIZE + list.size(), !level.children.empty());
    out.AddBytes(list);
    this->root = out.GetBytes();
}

const std::vector<quint8>& NNtfsIndex::GetRoot() const
{
    return this->root;
}

const std::vector<quint8>& NNtfsIndex::GetBlocks() const
{
    return this->blocks;
}

std::vector<quint8> NNtfsIndex::MakeEntry(const NEntry& entry)
{
    constexpr size_t ALIGNMENT = 8;
    NByteBuilder content;
    content.AddBytes(entry.key);
    content.AddBytes(entry.data);
    content.Pad(ALIGNMENT);
    NByteBuilder out;
    if(entry.data.empty())
    {
        out.AddLe(entry.file);
    }
    else
    {
        out.AddLe(static_cast<quint16>(END_SIZE + entry.key.size()));
        out.AddLe(static_cast<quint16>(entry.data.size()));
        out.AddLe(quint32{ 0 });
    }
    out.AddLe(static_cast<quint16>(END_SIZE + content.GetBytes().size()));
    out.AddLe(static_cast<quint16>(entry.key.size()));
    out.AddLe(quint32{ 0 });
    out.AddBytes(content.GetBytes());
    return out.GetBytes();
}

size_t NNtfsIndex::GetSize(const NLevel& level)
{
    size_t size = END_SIZE + level.children.size() * LINK_SIZE;
    for(const std::vector<quint8>& entry : level.entries)
    {
        size += entry.size();
    }
    return size;
}

std::vector<quint8> NNtfsIndex::Join(const NLevel& level)
{
    constexpr size_t SIZE_FIELD = 8;
    constexpr size_t FLAGS_FIELD = 12;
    std::vector<quint8> out;
    for(size_t index = 0; index <= level.entries.size(); index++)
    {
        const bool isEnd = index == level.entries.size();
        const bool hasChild = !level.children.empty();
        const size_t start = out.size();
        const std::vector<quint8> entry = isEnd ? std::vector<quint8>(END_SIZE) : level.entries[index];
        out.insert(out.end(), entry.begin(), entry.end());
        if(hasChild)
        {
            std::array<quint8, LINK_SIZE> link{};
            qToLittleEndian(level.children[index], link.data());
            out.insert(out.end(), link.begin(), link.end());
        }
        qToLittleEndian(static_cast<quint16>(out.size() - start), out.data() + start + SIZE_FIELD);
        qToLittleEndian(static_cast<quint16>((isEnd ? IS_END : 0) | (hasChild ? HAS_CHILD : 0)), out.data() + start + FLAGS_FIELD);
    }
    return out;
}

NNtfsIndex::NLevel NNtfsIndex::Split(const NLevel& level)
{
    constexpr size_t BLOCK_START = 64; // of the entries
    const bool hasChildren = !level.children.empty();
    const auto getNumber = [this]
    {
        const quint64 number = this->blocks.size() / BLOCK_SIZE;
        return number;
    };
    NLevel above;
    NLevel block;
    for(size_t index = 0; index < level.entries.size(); index++)
    {
        const std::vector<quint8>& entry = level.entries[index];
        const size_t linkSize = hasChildren ? 2 * LINK_SIZE : 0; // for this entry and for the end
        if(BLOCK_START + GetSize(block) + entry.size() + linkSize > BLOCK_SIZE)
        {
            // An entry between two blocks moves up. The last block may not be empty.
            const bool isLast = index + 1 == level.entries.size();
            std::vector<quint8> middle = isLast ? std::move(block.entries.back()) : entry;
            if(isLast)
            {
                block.entries.pop_back();
            }
            else if(hasChildren)
            {
                block.children.push_back(level.children[index]);
            }
            above.entries.push_back(std::move(middle));
            above.children.push_back(getNumber());
            AddBlock(block);
            block = {};
            if(!isLast)
            {
                continue;
            }
        }
        block.entries.push_back(entry);
        if(hasChildren)
        {
            block.children.push_back(level.children[index]);
        }
    }
    if(hasChildren)
    {
        block.children.push_back(level.children.back());
    }
    above.children.push_back(getNumber());
    AddBlock(block);
    return above;
}

void NNtfsIndex::AddBlock(const NLevel& level)
{
    constexpr quint16 LIST_POSITION = 40; // of the sector ends
    constexpr quint16 LIST_COUNT = BLOCK_SIZE / SECTOR_SIZE + 1;
    constexpr size_t HEADER_SIZE = 24;
    constexpr size_t ENTRIES_START = 40; // from the header of the list
    const std::vector<quint8> list = Join(level);
    NByteBuilder out;
    out.AddBytes(QByteArrayLiteral("INDX"));
    out.AddLe(LIST_POSITION);
    out.AddLe(LIST_COUNT);
    out.AddLe(quint64{ 0 });
    out.AddLe(static_cast<quint64>(this->blocks.size() / BLOCK_SIZE));
    AddListHeader(out, ENTRIES_START, list.size(), BLOCK_SIZE - HEADER_SIZE, !level.children.empty());
    out.AddBytes(QByteArray(static_cast<qsizetype>(HEADER_SIZE + ENTRIES_START - out.GetBytes().size()), '\0'));
    out.AddBytes(list);
    std::vector<quint8> block = out.GetBytes();
    block.resize(BLOCK_SIZE);
    ProtectSectors(block, LIST_POSITION);
    this->blocks.insert(this->blocks.end(), block.begin(), block.end());
}

void NNtfsIndex::ProtectSectors(std::span<quint8> block, size_t listPosition)
{
    constexpr std::array<quint8, 2> NUMBER{ 1, 0 };
    std::ranges::copy(NUMBER, block.begin() + static_cast<ptrdiff_t>(listPosition));
    for(size_t sector = 0; sector < block.size() / SECTOR_SIZE; sector++)
    {
        const std::span<quint8> end = block.subspan((sector + 1) * SECTOR_SIZE - NUMBER.size(), NUMBER.size());
        std::ranges::copy(end, block.begin() + static_cast<ptrdiff_t>(listPosition + (sector + 1) * NUMBER.size()));
        std::ranges::copy(NUMBER, end.begin());
    }
}

}
