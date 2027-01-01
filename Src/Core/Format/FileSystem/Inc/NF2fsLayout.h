#pragma once

#include "NByteBuilder.h"
#include "NPackLayout.h"
#include "NPackTree.h"

namespace NoAdZip
{

// Makes a volume with F2FS. It writes only to free segments, and has different ones for data, folders, and nodes.
class NF2fsLayout final
{
public:
    // size: of the volume. It gets larger if the files need more, and 0 is as small as possible. The items have to live as long as this.
    NF2fsLayout(const QList<NPackItem>& items, quint64 size);

    [[nodiscard]] const NPackLayout& GetLayout() const;

private:
    static constexpr quint32 BLOCK_SIZE = 4096;

    // The kinds of segments, in the order of their numbers
    enum NStreamKind
    {
        HOT_DATA,
        WARM_DATA,
        COLD_DATA,
        HOT_NODE,
        WARM_NODE,
        COLD_NODE,
        STREAM_COUNT
    };
    // Which node a block belongs to. The cleaner of the file system needs this.
    struct NOwner
    {
        quint32 node = 0;
        quint16 place = 0;
    };
    // Segments of one kind, which follow each other
    struct NStream
    {
        NPackLayout content;
        std::vector<NOwner> owners; // of each block
        quint32 firstSegment = 0;
    };
    // The blocks of a file
    struct NData
    {
        NStreamKind stream = WARM_DATA;
        quint32 first = 0;           // in the stream
        std::vector<quint32> blocks; // only of folders, which can have holes. The number in the stream, or HOLE
        quint32 count = 0;
        quint32 depth = 1; // of folders
    };
    struct NPlace
    {
        quint32 file = 0; // the inode that the node belongs to
        NStreamKind stream = HOT_NODE;
        quint32 index = 0;
    };
    // The tree of a file while it is made
    struct NTreeState
    {
        const NData& data;
        quint32 file;
        quint32 next = 0;  // block of the file
        quint32 nodes = 0; // without the inode
    };

    void AddFolder(const NPackNode& node);
    void AddFile(const NPackNode& node);
    void AddNodes();
    void AddInode(const NPackNode& node);
    [[nodiscard]] quint32 AddNode(NTreeState& state, int level);
    void AddAddresses(NByteBuilder& out, NTreeState& state, quint32 node, quint32 count);
    static void AddFooter(NByteBuilder& out, quint32 node, quint32 file, quint32 offset, bool isFolder);

    void SetGeometry(quint64 size);
    void SetSpare();
    [[nodiscard]] quint32 GetAddress(NStreamKind stream, quint32 index) const;
    [[nodiscard]] quint32 CountBlocks(quint32 segment) const;
    [[nodiscard]] static quint32 CountSegments(const NStream& stream);
    [[nodiscard]] static quint32 GetNumber(const NPackNode& node);
    [[nodiscard]] static bool IsInner(const NPackNode& node);

    void AddSuper();
    void AddCheckpoint(quint64 version);
    void AddUsage();
    void AddNodeTable();
    void AddSummaries();
    [[nodiscard]] NStreamKind FindStream(quint32 segment) const;
    [[nodiscard]] std::vector<quint8> MakeSummary(quint32 segment) const;

    NPackTree tree;
    std::vector<NData> files; // by the index of the node
    std::array<NStream, STREAM_COUNT> streams;
    std::vector<NPlace> places; // of the nodes, by their number
    quint32 usedSegments = 0;
    quint32 usageSegments = 0; // both copies
    quint32 tableSegments = 0;
    quint32 summarySegments = 0;
    quint32 mainSegments = 0;
    quint32 reservedSegments = 0;
    quint32 spareSegments = 0; // that files cannot use
    quint32 mainStart = 0;
    NPackLayout layout;
};

}
