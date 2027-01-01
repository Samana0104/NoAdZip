#pragma once

#include "NByteBuilder.h"
#include "NPackInput.h"
#include "NPackTree.h"

namespace NoAdZip
{

// Makes a volume with ext2. The blocks are used from the start to the end, so the volume can be written in one go.
class NExtLayout final
{
public:
    // size: of the volume. It gets larger if the files need more, and 0 is as small as possible. The items have to live as long as this.
    NExtLayout(const QList<NPackItem>& items, quint64 size);

    void Write(const NPackInput& input, NByteSink& sink);

private:
    static constexpr quint32 BLOCK_SIZE = 4096;
    static constexpr quint32 GROUP_BLOCKS = 8 * BLOCK_SIZE; // as many as a block has bits
    static constexpr quint32 INODE_SIZE = 256;
    static constexpr quint32 POINTERS = BLOCK_SIZE / sizeof(quint32); // in a block of block numbers
    static constexpr size_t PLACES = 15;                              // for block numbers in an inode

    struct NInode
    {
        std::array<quint32, PLACES> places{};
        quint64 size = 0;
        quint32 blockCount = 0;
        QByteArray data; // of folders and links
    };
    // Gets the blocks in the order in which they are on the disk. isData: the next part of the file, otherwise block numbers
    using NUseBlock = std::function<void(quint32 block, bool isData, const std::vector<quint32>& numbers)>;

    void MakeFolders();
    void SetGroups(quint64 size);
    [[nodiscard]] static bool HasSuperblock(quint32 group);
    // The blocks at the start of a group that hold no files
    [[nodiscard]] quint32 GetHeaderSize(quint32 group) const;
    [[nodiscard]] quint32 GetGroupSize(quint32 group) const;

    [[nodiscard]] quint32 Allocate();
    // Gives blocks to a file. level: how many steps of block numbers are between the inode and the data
    [[nodiscard]] quint32 AddTree(int level, quint64& left, const NUseBlock& use);
    void AddBlocks(NInode& inode, const NUseBlock& use);

    void WriteUntil(quint32 block, NByteSink& sink);
    [[nodiscard]] std::vector<quint8> MakeHeaderBlock(quint32 group, quint32 index) const;
    [[nodiscard]] std::vector<quint8> MakeSuperblock(quint32 group) const;
    [[nodiscard]] std::vector<quint8> MakeDescriptors() const;
    [[nodiscard]] std::vector<quint8> MakeBitmap(quint32 usedBits, quint32 validBits) const;
    void AddInode(NByteBuilder& table, quint32 number) const;
    [[nodiscard]] quint32 GetUsedBlocks(quint32 group) const;

    NPackTree tree;
    QByteArray id;
    std::vector<NInode> inodes; // by the index of the node
    quint32 blockCount = 0;
    quint32 groupCount = 0;
    quint32 groupInodes = 0;
    quint32 descriptorBlocks = 0;
    quint32 nextBlock = 0;
    quint32 usedEnd = 0; // behind the last block of a file
    quint32 writtenBlocks = 0;
};

}
