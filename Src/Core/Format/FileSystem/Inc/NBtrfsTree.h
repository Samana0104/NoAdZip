#pragma once

#include "NBtrfsStore.h"
#include "NByteBuilder.h"

namespace NoAdZip
{

// Makes a tree of Btrfs from items that come in their order. Full nodes are given away at once.
class NBtrfsTree final
{
public:
    using NKey = NBtrfsStore::NKey;
    static constexpr quint32 NODE_SIZE = 16384;
    static constexpr quint32 HEADER_SIZE = 101;
    static constexpr quint32 ITEM_SIZE = 25;
    static constexpr quint64 GENERATION = 1;

    // What is the same in all nodes of a volume
    struct NIdentity
    {
        QByteArray volume;
        QByteArray chunks;
    };
    // Returns the address of the next node.
    using NAllocate = std::function<quint64(int level)>;
    // data: nothing if the tree is only counted
    using NUse = std::function<void(quint64 address, const std::vector<quint8>& data)>;

    NBtrfsTree(quint64 owner, const NIdentity& identity, NAllocate allocate, NUse use);

    void Add(const NKey& key, const QByteArray& data);
    [[nodiscard]] NBtrfsStore::NRoot Finish();

    static void AddKey(NByteBuilder& out, const NKey& key);

private:
    struct NChild
    {
        NKey key;
        quint64 address = 0;
    };

    void EndLeaf();
    void EndBranch(size_t level);
    void AddChild(size_t level, const NChild& child);
    void WriteNode(quint64 address, int level, size_t count, std::vector<quint8> node) const;

    quint64 owner;
    const NIdentity& identity;
    NAllocate allocate;
    NUse use;
    std::vector<std::pair<NKey, QByteArray>> items; // of the current leaf
    size_t used = HEADER_SIZE;
    std::vector<std::vector<NChild>> branches; // the current node of each level
};

}
