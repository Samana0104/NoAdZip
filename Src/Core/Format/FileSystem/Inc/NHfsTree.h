#pragma once

#include "NByteBuilder.h"

namespace NoAdZip
{

// Builds a B-tree as HFS+ keeps its lists of files, with keys that are in order already.
class NHfsTree final
{
public:
    // maxKeySize: without the number before the key. hasNames: the keys have names whose case matters
    NHfsTree(quint32 nodeSize, quint16 maxKeySize, bool hasNames);

    // key: with its size in front. The keys have to come in order.
    void Add(const std::vector<quint8>& key, const std::vector<quint8>& value);
    // The whole file of the tree
    [[nodiscard]] QByteArray Finish();

private:
    struct NNode
    {
        std::vector<std::vector<quint8>> records;
        size_t size = 0;
    };

    [[nodiscard]] static size_t GetKeySize(const std::vector<quint8>& record);
    void AddRecord(std::vector<NNode>& level, std::vector<quint8> record) const;
    [[nodiscard]] QByteArray MakeNode(const NNode& node, qint8 kind, quint8 height, quint32 next, quint32 previous) const;
    [[nodiscard]] QByteArray MakeHeader(quint32 nodeCount, quint32 rootNode) const;

    quint32 nodeSize;
    quint16 maxKeySize;
    bool hasNames;
    quint32 recordCount = 0;
    std::vector<std::vector<NNode>> levels; // the leaves first
};

}
