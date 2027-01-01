#pragma once

#include "NArchiveWriter.h"
#include "NBlockUnpacker.h"
#include "NByteBuilder.h"
#include "NOrderedPool.h"
#include "NPackTree.h"

namespace NoAdZip
{

// Makes an image with JFFS2, the file system of small flash memories. It is a list of names and pieces of files.
class NJffs2Builder final
{
public:
    NJffs2Builder(const NPackJob& job, const NPackInput& input, NFileWriter& out);

    [[nodiscard]] static QStringList GetMethods(); // the first one is the best for most devices

    void Write();

private:
    struct NPiece
    {
        quint32 number = 0; // of the file
        quint32 version = 0;
        quint32 mode = 0;
        quint32 fileSize = 0;
        quint32 time = 0;
        quint32 offset = 0;
    };

    void AddName(const NPackNode& node);
    void AddContent(const NPackNode& node, NByteSource& source, NOrderedPool& pool);
    void AddPiece(const NPiece& piece, std::span<const quint8> data, std::span<const quint8> packed);
    // Nodes do not cross the end of a block. checked: how many bytes the sum of the header covers
    void AddNode(NByteBuilder& node, size_t checked, size_t sumPlace);

    const NPackInput& input;
    NFileWriter& out;
    NPackTree tree;
    NPackLevel level;
    NBlockMethod method = NBlockMethod::ZLIB;
    quint8 methodNumber = 0;
    quint64 eraseSize = 0;
    std::vector<quint32> versions; // of the folders, by the index of the node
};

}
