#pragma once

#include "NByteSource.h"
#include "NFileReader.h"

namespace NoAdZip
{

// The inodes and the data of EROFS, a read-only file system of Android and containers. Safe to use from several threads.
class NErofsImage final
{
public:
    enum class NLayout : quint8
    {
        PLAIN = 0,
        PACKED = 1, // with an index of 8 bytes for each cluster
        TAIL = 2,   // the last block comes after the inode
        PACKED_SMALL = 3,
        CHUNKS = 4
    };

    struct NInode
    {
        NLayout layout = NLayout::PLAIN;
        quint32 mode = 0;
        quint32 linkCount = 0;
        qint64 seconds = 0;
        quint64 size = 0;
        quint64 start = 0;     // the first block, or something else for some layouts
        quint64 end = 0;       // the position after the inode and its attributes
        bool isInMeta = false; // end is in the file with packed inodes
    };

    explicit NErofsImage(NFileReaderPtr file);

    [[nodiscard]] NInode ReadInode(quint64 number) const;
    [[nodiscard]] NSourcePtr OpenData(const NInode& inode) const;
    [[nodiscard]] quint64 GetRoot() const;
    [[nodiscard]] quint64 GetDirectoryBlockSize() const;

private:
    // A piece of a packed file
    struct NExtentItem
    {
        enum class NKind
        {
            HOLE,
            PACKED,
            STORED,
            ROTATED, // the data is at its place in the block of the file, so it can start again at the front
            SHARED   // in the file that holds the ends of many files
        };
        quint64 position = 0; // in the file
        NKind kind = NKind::PACKED;
        quint8 method = 0;
        quint64 offset = 0;
        quint64 packedSize = 0;
        bool isInMeta = false; // offset is in the file with packed inodes
    };
    // What the index says about one cluster
    struct NCluster
    {
        quint8 type = 0;
        quint32 start = 0; // where the next piece starts in the cluster
        quint64 block = 0;
        quint32 blockCount = 0; // only in the cluster after the start, and 0 if it is not stored
    };
    struct NMap
    {
        quint32 tailOffset = 0;
        quint16 tailSize = 0;
        quint16 flags = 0;
        quint8 methods = 0;
        unsigned clusterShift = 0;
        quint64 highOffset = 0;
    };

    [[nodiscard]] const NFileReaderPtr& GetContainer(bool isInMeta) const;
    [[nodiscard]] std::vector<NExtentItem> ReadExtents(const NInode& inode) const;
    // Returns the position after the index.
    [[nodiscard]] quint64 ReadFullIndex(const NFileReader& container, std::vector<NCluster>& clusters, quint64 offset) const;
    [[nodiscard]] quint64 ReadSmallIndex(const NFileReader& container, std::vector<NCluster>& clusters, quint64 offset, const NMap& map) const;
    void ReadPack(std::span<NCluster> clusters, const QByteArray& pack, const NMap& map) const;
    [[nodiscard]] std::vector<NExtentItem> ReadExtentList(const NInode& inode, const NMap& map, quint64 offset) const;
    [[nodiscard]] NSourcePtr OpenPacked(const NInode& inode) const;
    [[nodiscard]] NSourcePtr OpenChunks(const NInode& inode) const;
    [[nodiscard]] std::vector<quint8> Unpack(const NExtentItem& extent, quint64 size) const;

    NFileReaderPtr file;
    NFileReaderPtr shared; // the unpacked ends of many files
    NFileReaderPtr meta;   // the unpacked inodes, if they are packed
    unsigned blockShift = 0;
    quint64 blockSize = 0;
    quint64 directoryBlockSize = 0;
    quint64 metaOffset = 0;
    quint64 root = 0;
    qint64 firstSecond = 0;
    quint32 features = 0;
};

}
