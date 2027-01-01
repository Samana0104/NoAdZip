#pragma once

#include "NPackLayout.h"
#include "NPackTree.h"
#include "NXfsFolder.h"

namespace NoAdZip
{

// Makes a volume with XFS, version 5. It has groups of the same size, and each keeps its inodes and its free space in trees.
class NXfsLayout final
{
public:
    // size: of the volume. It gets larger if the files need more, and 0 is as small as possible. The items have to live as long as this.
    NXfsLayout(const QList<NPackItem>& items, quint64 size);

    [[nodiscard]] const NPackLayout& GetLayout() const;

private:
    // Blocks that follow each other, in the file and on the disk
    struct NExtent
    {
        quint64 first = 0; // in the file
        quint64 block = 0; // on the disk, counted without gaps between the groups
        quint32 count = 0;
    };
    struct NInode
    {
        QByteArray inner; // what fits into the inode
        std::unique_ptr<NXfsFolder> folder;
        quint64 size = 0;
        std::vector<NExtent> extents;
    };
    struct NPiece
    {
        const NPackNode* node = nullptr;
        NExtent extent;
        quint64 dataOffset = 0; // in the blocks of a folder
    };

    void SetGeometry(quint64 size);
    [[nodiscard]] quint64 CountBlocks() const;
    void SetGroups(quint64 blocks);
    // Returns false if there is not enough space.
    [[nodiscard]] bool AllocateAll();
    [[nodiscard]] bool Allocate(const NPackNode& node, quint64 first, quint64 count);
    void MakeFolder(const NPackNode& node);

    [[nodiscard]] quint64 GetNumber(quint64 index) const;
    [[nodiscard]] static quint64 GetNumberIndex(const NPackNode& node);
    [[nodiscard]] quint64 GetInodeStart(quint64 group) const;
    [[nodiscard]] quint64 GetDataStart(quint64 group) const;
    [[nodiscard]] quint64 CountChunks(quint64 group) const;
    [[nodiscard]] static quint64 CountTreeBlocks(quint64 chunks);
    [[nodiscard]] quint64 GetFreeBlocks(quint64 group) const;
    [[nodiscard]] quint32 CountFreeInodes(quint64 chunk) const;
    [[nodiscard]] quint64 ToNumber(quint64 block) const;

    void Write();
    void WriteUntil(quint64 block);
    void WriteGroup(quint64 group);
    void WriteLog();
    void WritePiece(const NPiece& piece);
    [[nodiscard]] std::vector<quint8> MakeSuper() const;
    [[nodiscard]] std::vector<quint8> MakeSpaceState(quint64 group) const;
    [[nodiscard]] std::vector<quint8> MakeInodeState(quint64 group) const;
    [[nodiscard]] std::vector<quint8> MakeSpareList(quint64 group) const;
    void WriteSpaceTree(quint64 group, const QByteArray& magic);
    void MakeInodeTree(quint64 group);
    [[nodiscard]] NByteBuilder StartTreeBlock(quint64 group, quint64 place, const QByteArray& magic, quint32 level, quint32 count, std::pair<quint32, quint32> neighbors) const;
    void WriteInodes(quint64 group);
    [[nodiscard]] std::vector<quint8> MakeInode(quint64 index) const;

    NPackTree tree;
    QByteArray id;
    std::vector<NInode> inodes; // by the index of the node
    quint64 inodeCount = 0;
    quint64 groupCount = 0;
    quint64 groupBlocks = 0;
    quint64 groupChunks = 0; // of inodes
    int groupShift = 0;      // bits for a block of a group
    quint64 logBlocks = 0;
    quint64 logGroup = 0;
    quint64 next = 0;
    std::vector<NPiece> pieces;
    std::vector<std::vector<quint8>> inodeTree; // of the current group, the root first
    QHash<size_t, QByteArray> folderBlocks;
    NPackLayout layout;
};

}
