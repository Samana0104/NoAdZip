#pragma once

#include "NByteSink.h"
#include "NPackTree.h"

namespace NoAdZip
{

// Where the data of a file is in a squashfs image
struct NSquashPackedFile
{
    static constexpr quint32 NO_FRAGMENT = 0xFFFFFFFF;

    quint64 start = 0;
    std::vector<quint32> blockSizes; // packed, with a bit for blocks that are stored
    quint64 sparseSize = 0;          // blocks of zeros, which are left out
    quint32 fragment = NO_FRAGMENT;  // small files share blocks
    quint32 fragmentOffset = 0;
};

// Packs a table of squashfs into blocks of 8 KB.
class NSquashMetadata final
{
public:
    using NPack = std::function<std::vector<quint8>(std::span<const quint8> data)>;

    static constexpr size_t BLOCK_SIZE = 8192;

    explicit NSquashMetadata(NPack pack);

    void Add(std::span<const quint8> data);
    // The place of the next data: the block in the packed table, and the position in it
    [[nodiscard]] quint32 GetBlockPos() const;
    [[nodiscard]] quint16 GetOffset() const;
    // Writes everything, and returns the start of each block in the packed table.
    std::vector<quint64> Finish(NByteSink& sink);

private:
    void EndBlock();

    NPack pack;
    std::vector<quint8> pending;
    std::vector<quint8> packed;
    std::vector<quint64> starts;
};

// Builds the lists of files and folders of a squashfs image.
class NSquashTables final
{
public:
    // files: by the index of the node
    NSquashTables(const NPackTree& tree, const std::vector<NSquashPackedFile>& files, NSquashMetadata& inodes, NSquashMetadata& folders);

    [[nodiscard]] quint64 GetRootInode() const;

private:
    struct NPlace
    {
        quint32 block = 0;
        quint16 offset = 0;
        quint16 type = 0;
    };

    // Numbers all nodes, with those in a folder before the folder itself.
    void AddNumbers(const NPackNode& node);
    void AddNode(const NPackNode& node);
    void AddFile(const NPackNode& node, class NByteBuilder& inode);
    void AddFolder(const NPackNode& node, class NByteBuilder& inode);
    [[nodiscard]] static quint16 GetType(const NPackNode& node);

    const std::vector<NSquashPackedFile>& files;
    NSquashMetadata& inodes;
    NSquashMetadata& folders;
    std::vector<quint32> numbers;
    std::vector<NPlace> places;
    quint32 lastNumber = 0;
    quint64 rootInode = 0;
};

}
