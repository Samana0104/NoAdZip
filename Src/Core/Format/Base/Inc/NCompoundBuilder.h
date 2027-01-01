#pragma once

#include "NFileWriter.h"
#include "NPackInput.h"
#include "NPackTree.h"

namespace NoAdZip
{

// Writes compound files, the containers of old Office documents. All files of the tree become streams, and folders become storages.
class NCompoundBuilder final
{
public:
    using NClassId = std::array<quint8, 16>;

    NCompoundBuilder(const NPackTree& tree, const NClassId& classId, const NPackInput& input);

    void Write(NFileWriter& out);

private:
    static constexpr quint32 NO_NODE = 0xFFFFFFFF;

    struct NNode
    {
        const NPackNode* node = nullptr;
        QString name; // as it is stored
        quint32 left = NO_NODE;
        quint32 right = NO_NODE;
        quint32 child = NO_NODE;
        quint32 firstSector = 0;
        quint64 size = 0;
    };

    void AddFolder(const NPackNode& folder, quint32 parent);
    // Makes a balanced tree of the nodes in a sorted list, and returns its top.
    [[nodiscard]] quint32 Link(std::span<const quint32> sorted);
    // Adds a chain of sectors to a table, and returns the first one.
    [[nodiscard]] static quint32 AddChain(std::vector<quint32>& table, quint64 count);
    [[nodiscard]] QByteArray MakeNode(const NNode& node, bool isRoot) const;

    const NPackInput& input;
    NClassId classId;
    std::vector<NNode> nodes;
};

}
