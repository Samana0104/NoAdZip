#pragma once

#include "NArchiveWriter.h"
#include "NBlockUnpacker.h"
#include "NBtrfsTree.h"
#include "NPackTree.h"

namespace NoAdZip
{

// Makes a volume with Btrfs on one disk. The data comes first, and then the trees that describe it.
class NBtrfsBuilder final
{
public:
    NBtrfsBuilder(const NPackJob& job, const NPackInput& input, NFileWriter& out);

    [[nodiscard]] static QStringList GetMethods();

    void Write();

private:
    using NKey = NBtrfsStore::NKey;
    using NRoot = NBtrfsStore::NRoot;

    // Data of a file that follows itself on the disk
    struct NExtent
    {
        quint64 inode = 0;
        quint64 offset = 0; // in the file
        quint64 size = 0;   // in the file, in whole sectors
        quint64 address = 0;
        quint64 diskSize = 0;
        bool isPacked = false;
    };
    // Where the sums of some sectors without a gap start
    struct NSumRange
    {
        quint64 address = 0;
        size_t first = 0;
    };
    // A part of the disk for one kind of content
    struct NChunk
    {
        quint64 start = 0;
        quint64 size = 0;
        quint64 kind = 0;
        quint64 used = 0;
    };
    struct NNode
    {
        quint64 address = 0;
        quint64 owner = 0;
        int level = 0;
    };
    // A tree that is written after all others, so its size has to be known before
    struct NPlan
    {
        size_t deviceNodes = 1;
        std::vector<NNode> extentNodes;
    };

    void WriteData();
    void AddPiece(quint64 inode, std::span<const quint8> data, const std::vector<quint8>& packed);
    [[nodiscard]] std::vector<quint8> Pack(std::span<const quint8> data) const;
    [[nodiscard]] std::vector<quint8> PackSectors(std::span<const quint8> data) const;

    void WriteFiles();
    void AddFile(NBtrfsTree& out, const NPackNode& node, std::vector<NExtent>::const_iterator& extent);
    void AddFolder(NBtrfsTree& out, const NPackNode& node, quint64 parentIndex);
    void WriteSums();
    void WriteEmptyFolder();
    void WriteDevice(const NBtrfsTree::NUse& use, const NBtrfsTree::NAllocate& allocate);
    void WriteMain(const NRoot& extentRoot);
    void WriteChunks();
    void WriteSuper();

    void MakeChunks(quint64 end);
    void MakePlan();
    void AddExtents(NBtrfsTree& out, const std::vector<NNode>& nodes) const;
    [[nodiscard]] std::vector<NNode> CountExtentNodes(const std::vector<NNode>& nodes, quint64& address) const;

    // The next place for some data or a node. Parts for copies of the superblock are left out.
    [[nodiscard]] static quint64 FindPlace(quint64 address, quint64 size, quint64 areaStart);
    [[nodiscard]] NBtrfsTree StartTree(quint64 owner);
    void WriteAt(quint64 address, std::span<const quint8> data);
    void WriteUntil(quint64 address);

    [[nodiscard]] static QByteArray MakeInode(quint64 size, quint64 bytes, quint32 links, quint32 mode, quint64 time);
    [[nodiscard]] static QByteArray MakeReference(quint64 index, const QByteArray& name);
    [[nodiscard]] static QByteArray MakeName(const NKey& place, quint8 kind, const QByteArray& name);
    [[nodiscard]] static QByteArray MakeRoot(const NRoot& root, quint64 folder, quint64 time);
    [[nodiscard]] QByteArray MakeChunk(const NChunk& chunk) const;
    [[nodiscard]] QByteArray MakeDevice() const;

    const NPackInput& input;
    NFileWriter& out;
    NPackTree tree;
    NPackLevel level;
    NBlockMethod method = NBlockMethod::STORED;
    quint8 methodNumber = 0;
    quint64 feature = 0; // that the method needs
    quint64 wantedSize = 0;
    quint64 time = 0;
    NBtrfsTree::NIdentity identity;
    QByteArray deviceId;
    std::vector<NExtent> extents;
    std::vector<quint32> sums;
    std::vector<NSumRange> sumRanges;
    quint64 dataEnd = 0;
    quint64 nodeStart = 0;
    quint64 nodeEnd = 0;
    std::vector<NNode> nodes;
    std::vector<NNode> chunkNodes;
    std::vector<NChunk> chunks; // by their address
    NPlan plan;
    NRoot fileRoot;
    NRoot sumRoot;
    NRoot deviceRoot;
    NRoot emptyRoot;
    NRoot mainRoot;
    NRoot chunkRoot;
    quint64 diskSize = 0;
};

}
