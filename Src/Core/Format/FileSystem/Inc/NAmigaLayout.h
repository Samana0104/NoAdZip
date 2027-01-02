#pragma once

#include "NPackLayout.h"
#include "NPackTree.h"

namespace NoAdZip
{

// Makes a volume with the fast file system of the Amiga: a floppy disk, or a hard disk if the files need more.
class NAmigaLayout final
{
public:
    // size: of the volume. It gets larger if the files need more, and 0 is as small as possible. The items have to live as long as this.
    NAmigaLayout(const QList<NPackItem>& items, quint64 size);

    [[nodiscard]] const NPackLayout& GetLayout() const;

private:
    struct NPlace
    {
        quint32 header = 0;
        std::vector<quint32> lists; // more blocks with the places of the data
        std::vector<quint32> data;
    };

    void SetPlaces();
    [[nodiscard]] quint32 TakeBlock();
    // The number of blocks that the map of the free blocks needs
    [[nodiscard]] static quint32 CountMapBlocks(quint32 blockCount);

    // Blocks come in their order. The root and the map go in between when their place is reached.
    void AddBlock(const std::vector<quint8>& block);
    void AddReserved();
    void AddNode(const NPackNode& node);
    void AddRoot();
    void AddMap();
    [[nodiscard]] std::vector<quint8> MakeTable(const NPackNode& node) const;
    [[nodiscard]] std::vector<quint8> MakeHeader(const NPackNode& node) const;
    void AddData(const NPackNode& node);

    NPackTree tree;
    std::vector<NPlace> places;            // by the index of the node
    std::vector<QByteArray> names;         // the same
    std::vector<quint32> nextWithSameHash; // the same
    quint32 blockCount = 0;
    quint32 rootBlock = 0;
    quint32 reservedEnd = 0; // after the root and the map
    quint32 nextBlock = 0;
    NPackLayout layout;
};

}
