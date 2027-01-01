#pragma once

#include "NArchiveWriter.h"
#include "NBlockUnpacker.h"
#include "NByteBuilder.h"
#include "NFlashTree.h"
#include "NOrderedPool.h"
#include "NPackTree.h"

namespace NoAdZip
{

// Makes a volume with UBIFS, the file system of large flash memories.
class NUbifsBuilder final
{
public:
    struct NGeometry
    {
        quint32 blockSize = 0;
        quint32 pageSize = 0;  // that is written at once
        quint32 maxBlocks = 0; // that the volume can grow to. 0: as many as are useful
    };
    // Gets the blocks from the first one on, and then the ones at the start again with their real content.
    using NWriteBlock = std::function<void(quint32 block, std::span<const quint8> data)>;

    NUbifsBuilder(const NPackJob& job, const NPackInput& input, const NGeometry& geometry, NWriteBlock writeBlock);

    [[nodiscard]] static QStringList GetMethods(); // the first one is the best for most devices
    // Returns the number of blocks.
    [[nodiscard]] quint32 Write();

    // For an image that is only the volume
    static void WriteImage(const NPackJob& job, const NPackInput& input, NFileWriter& out);

private:
    struct NItem
    {
        quint64 key = 0;
        NFlashTree::NPlace place;
        quint32 size = 0;
    };

    void SetGeometry();
    void AddFile(const NPackNode& node, NOrderedPool& pool);
    void AddInode(const NPackNode& node, quint64 size, const QByteArray& data);
    void AddNames(const NPackNode& folder);
    void AddIndex();
    void AddHeadBlocks();

    [[nodiscard]] NByteBuilder StartNode(quint8 type);
    void FinishNode(NByteBuilder& node) const;
    [[nodiscard]] NItem AddNode(NByteBuilder node, quint64 key);
    void EndBlock();
    void WriteHeadBlock(quint32 block, const std::vector<quint8>& data) const;
    [[nodiscard]] quint32 GetDark(quint32 space) const;

    const NPackInput& input;
    NGeometry geometry;
    NWriteBlock writeBlock;
    NPackTree tree;
    NPackLevel level;
    NBlockMethod method = NBlockMethod::LZO;
    quint16 methodNumber = 0;
    std::optional<NFlashTree> spaceTree;
    quint64 journalSize = 0;
    quint32 logBlocks = 0;
    quint32 dataStart = 0; // the first block that holds files
    quint64 number = 0;    // each node has a higher one
    std::vector<NItem> items;
    std::vector<quint8> block; // that is filled now
    std::vector<NFlashTree::NSpace> spaces;
    bool isIndex = false; // the block holds the index
    NItem root;
    NFlashTree::NPlace indexEnd;
    quint64 indexSize = 0;
};

}
