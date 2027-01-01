#pragma once

#include "NArchiveWriter.h"
#include "NBlockUnpacker.h"
#include "NPackTree.h"

namespace NoAdZip
{

// Makes an image with EROFS, the read-only file system of Android and of containers.
class NErofsBuilder final
{
public:
    NErofsBuilder(const NPackJob& job, const NPackInput& input, NFileWriter& out);

    static constexpr QLatin1StringView METHOD_SLOT{ "method" };
    [[nodiscard]] static QStringList GetMethods(); // the first one is the best for most devices

    void Write();

private:
    static constexpr quint64 BLOCK_SIZE = 4096;

    struct NInode
    {
        quint64 offset = 0; // in the image
        quint64 size = 0;
        quint64 tailSize = 0; // the end of the data, which follows the inode
        quint32 start = 0;    // the first block of the rest
        bool isPacked = false;
    };
    // The part of the index that belongs to one piece of data
    struct NFileState
    {
        std::vector<quint8> index;
        quint32 start = 0;
        quint32 blocks = 0; // packed
        bool hasPacked = false;
    };

    void PlaceInodes();
    [[nodiscard]] QByteArray MakeFolder(const NPackNode& node) const;
    void WriteFolders();
    void WriteFiles();
    void AddPiece(NFileState& state, std::span<const quint8> data, const std::vector<quint8>& packed);
    void WriteInode(const NPackNode& node, const QByteArray& tail);
    void WriteSuper();
    void WriteZeros(quint64 size);
    [[nodiscard]] quint32 GetNextBlock() const;
    [[nodiscard]] quint64 GetNumber(const NPackNode& node) const;

    const NPackInput& input;
    NFileWriter& out;
    NPackTree tree;
    NPackLevel level;
    NBlockMethod method = NBlockMethod::STORED;
    size_t pieceSize = 0;       // that is packed at once
    std::vector<NInode> inodes; // by the index of the node
};

}
