#include "NBtrfsTree.h"

#include "NArchiveError.h"
#include "NCrc32c.h"

namespace NoAdZip
{

NBtrfsTree::NBtrfsTree(quint64 owner, const NIdentity& identity, NAllocate allocate, NUse use)
    : owner(owner)
    , identity(identity)
    , allocate(std::move(allocate))
    , use(std::move(use))
{
}

void NBtrfsTree::AddKey(NByteBuilder& out, const NKey& key)
{
    out.AddLe(key.id);
    out.AddU8(key.type);
    out.AddLe(key.offset);
}

void NBtrfsTree::Add(const NKey& key, const QByteArray& data)
{
    const size_t size = ITEM_SIZE + static_cast<size_t>(data.size());
    if(size > NODE_SIZE - HEADER_SIZE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    if(this->used + size > NODE_SIZE)
    {
        EndLeaf();
    }
    this->items.emplace_back(key, data);
    this->used += size;
}

// The list of items is at the start, and their data at the end.
void NBtrfsTree::EndLeaf()
{
    const quint64 address = this->allocate(0);
    if(this->use)
    {
        std::vector<quint8> node(NODE_SIZE);
        NByteBuilder list;
        size_t end = NODE_SIZE;
        for(const auto& [key, data] : this->items)
        {
            end -= static_cast<size_t>(data.size());
            std::ranges::copy(data, node.begin() + static_cast<ptrdiff_t>(end));
            AddKey(list, key);
            list.AddLe(static_cast<quint32>(end - HEADER_SIZE));
            list.AddLe(static_cast<quint32>(data.size()));
        }
        std::ranges::copy(list.GetBytes(), node.begin() + HEADER_SIZE);
        WriteNode(address, 0, this->items.size(), std::move(node));
    }
    const NKey first = this->items.empty() ? NKey{} : this->items.front().first;
    this->items.clear();
    this->used = HEADER_SIZE;
    AddChild(0, { first, address });
}

void NBtrfsTree::AddChild(size_t level, const NChild& child)
{
    constexpr size_t CHILD_SIZE = 33;
    constexpr size_t MAX_CHILDREN = (NODE_SIZE - HEADER_SIZE) / CHILD_SIZE;
    if(level == this->branches.size())
    {
        this->branches.emplace_back();
    }
    if(this->branches[level].size() == MAX_CHILDREN)
    {
        EndBranch(level);
    }
    this->branches[level].push_back(child);
}

void NBtrfsTree::EndBranch(size_t level)
{
    const std::vector<NChild> children = std::exchange(this->branches[level], {});
    const quint64 address = this->allocate(static_cast<int>(level) + 1);
    if(this->use)
    {
        NByteBuilder list;
        for(const NChild& child : children)
        {
            AddKey(list, child.key);
            list.AddLe(child.address);
            list.AddLe(GENERATION);
        }
        std::vector<quint8> node(NODE_SIZE);
        std::ranges::copy(list.GetBytes(), node.begin() + HEADER_SIZE);
        WriteNode(address, static_cast<int>(level) + 1, children.size(), std::move(node));
    }
    AddChild(level + 1, { children.front().key, address });
}

NBtrfsStore::NRoot NBtrfsTree::Finish()
{
    if(!this->items.empty() || this->branches.empty())
    {
        EndLeaf();
    }
    size_t level = 0;
    while(level + 1 < this->branches.size() || this->branches[level].size() > 1)
    {
        EndBranch(level);
        level++;
    }
    return { this->branches[level].front().address, static_cast<int>(level) };
}

void NBtrfsTree::WriteNode(quint64 address, int level, size_t count, std::vector<quint8> node) const
{
    constexpr size_t SUM_SIZE = 32;
    constexpr quint64 FLAGS = 1 | (1ULL << 56); // written, and with the newer kind of back references
    NByteBuilder header;
    header.AddBytes(std::vector<quint8>(SUM_SIZE));
    header.AddBytes(this->identity.volume);
    header.AddLe(address);
    header.AddLe(FLAGS);
    header.AddBytes(this->identity.chunks);
    header.AddLe(GENERATION);
    header.AddLe(this->owner);
    header.AddLe(static_cast<quint32>(count));
    header.AddU8(static_cast<quint8>(level));
    std::ranges::copy(header.GetBytes(), node.begin());
    qToLittleEndian(NCrc32c::Update(0, node.data() + SUM_SIZE, node.size() - SUM_SIZE), node.data());
    this->use(address, node);
}

}
