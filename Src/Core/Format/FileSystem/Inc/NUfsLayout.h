#pragma once

#include <QDateTime>

#include "NByteBuilder.h"
#include "NPackLayout.h"
#include "NPackTree.h"

namespace NoAdZip
{

// Makes a volume with UFS2 as in FreeBSD. It has groups, each with its own inodes, and files can end in a fragment of a block.
class NUfsLayout final
{
public:
    // size: of the volume. It gets larger if the files need more, and 0 is as small as possible. The items have to live as long as this.
    NUfsLayout(const QList<NPackItem>& items, quint64 size);

    [[nodiscard]] const NPackLayout& GetLayout() const;

private:
    static constexpr size_t DIRECT_COUNT = 12;
    static constexpr size_t LEVEL_COUNT = 3;

    struct NInode
    {
        QByteArray data; // of folders and links
        quint64 size = 0;
        quint64 fragments = 0;
        std::array<quint64, DIRECT_COUNT + LEVEL_COUNT> places{};
    };
    // Something that follows itself on the disk
    struct NPiece
    {
        quint64 fragment = 0;
        quint64 count = 0;
        const NPackNode* node = nullptr; // nothing for a list of places
        quint64 offset = 0;              // in the file
        std::vector<quint64> places;
    };
    struct NGroupState
    {
        quint32 folders = 0;
        quint32 freeBlocks = 0;
        quint32 freeInodes = 0;
        quint32 freeFragments = 0; // in blocks that are used in part
    };

    void MakeFolders();
    void SetGeometry(quint64 size);
    [[nodiscard]] quint64 EstimateFragments() const;
    void AllocateAll();
    void AllocateFile(const NPackNode& node);
    // Returns where the block is. level: how many steps of places are between this block and the data
    [[nodiscard]] quint64 AllocateTree(const NPackNode& node, int level, quint64& offset);
    void AddData(const NPackNode& node, quint64 fragment, quint64 count, quint64 offset);
    // count: of fragments, which are never in two blocks
    [[nodiscard]] quint64 Allocate(quint64 count);

    [[nodiscard]] quint64 GetGroupSize(quint64 group) const;
    [[nodiscard]] quint64 GetStateSize() const;
    void Write();
    void WriteUntil(quint64 fragment);
    void WritePiece(const NPiece& piece);
    void WriteGroup(quint64 group);
    [[nodiscard]] std::vector<quint8> MakeSuper() const;
    [[nodiscard]] std::vector<quint8> MakeGroup(quint64 group);
    [[nodiscard]] std::vector<quint8> MakeInodes(quint64 group) const;
    void AddInode(NByteBuilder& table, const NPackNode* node) const;
    void CountGroups();

    NPackTree tree;
    qint64 time = 0;
    std::array<quint32, 2> id{};
    std::vector<NInode> inodes; // by the index of the node
    quint64 groupCount = 0;
    quint64 groupFragments = 0;
    quint64 groupInodes = 0;
    quint64 dataStart = 0; // in a group
    quint64 summarySize = 0;
    quint64 fragmentCount = 0;
    quint64 next = 0;
    std::vector<NPiece> pieces;
    std::vector<bool> used; // fragments
    std::vector<NGroupState> groups;
    NPackLayout layout;
};

}
