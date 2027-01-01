#pragma once

#include "NByteBuilder.h"

namespace NoAdZip
{

// The content of a folder of XFS. Small ones are in their inode. The others have blocks with names, and
// if there are many, trees with the hashes of the names and lists with the free space at other places.
class NXfsFolder final
{
public:
    static constexpr quint32 BLOCK_SIZE = 4096;

    enum class NKind : quint8
    {
        FILE = 1,
        FOLDER = 2,
        LINK = 7
    };
    struct NItem
    {
        QByteArray name;
        quint64 inode = 0;
        NKind kind = NKind::FILE;
    };
    // Blocks that follow each other in the folder
    struct NPart
    {
        quint64 first = 0;
        quint32 count = 0;
    };
    // Where a block of the folder is, in sectors
    using NFindBlock = std::function<quint64(quint64 block)>;

    // items: without the folder itself and the one above it
    NXfsFolder(quint64 inode, quint64 parent, std::vector<NItem> items);

    // Empty if it does not fit into an inode
    [[nodiscard]] QByteArray GetInner() const;
    [[nodiscard]] std::vector<NPart> GetParts() const;
    // All blocks of all parts
    [[nodiscard]] std::vector<quint8> MakeBlocks(const QByteArray& volume, const NFindBlock& find) const;

private:
    struct NHash
    {
        quint32 hash = 0;
        quint32 place = 0;
    };
    struct NTreeBlock
    {
        quint32 number = 0; // from the start of the tree
        quint32 level = 0;
        quint32 next = 0;
        quint32 previous = 0;
        std::vector<NHash> items;
    };

    [[nodiscard]] static quint32 GetItemSize(const QByteArray& name);
    [[nodiscard]] static quint32 GetHash(const QByteArray& name);
    void PlaceItems(quint32 blockEnd);
    void MakeTree();
    [[nodiscard]] std::vector<quint8> MakeDataBlock(size_t index, const QByteArray& volume, quint64 sector) const;
    [[nodiscard]] std::vector<quint8> MakeTreeBlock(const NTreeBlock& block, const QByteArray& volume, quint64 sector) const;
    [[nodiscard]] std::vector<quint8> MakeFreeBlock(quint32 index, const QByteArray& volume, quint64 sector) const;
    static void AddIdentity(NByteBuilder& out, const QByteArray& volume, quint64 sector, quint64 inode);

    quint64 inode;
    std::vector<NItem> items;
    bool isSingle = false;          // one block with everything
    std::vector<size_t> starts;     // the first item of each block
    std::vector<quint32> places;    // of the items in the folder
    std::vector<quint32> blockEnds; // where the free space of each block starts
    std::vector<NHash> hashes;      // sorted
    std::vector<NTreeBlock> tree;   // the root first
    quint32 freeBlocks = 0;
};

}
