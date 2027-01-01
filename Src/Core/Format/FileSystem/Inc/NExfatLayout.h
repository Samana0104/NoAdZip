#pragma once

#include "NByteBuilder.h"
#include "NPackLayout.h"
#include "NPackTree.h"
#include "NUpperCase.h"

namespace NoAdZip
{

// Makes a volume with exFAT.
class NExfatLayout final
{
public:
    // size: of the volume. It gets larger if the files need more, and 0 is as small as possible. The items have to live as long as this.
    NExfatLayout(const QList<NPackItem>& items, quint64 size);

    [[nodiscard]] const NPackLayout& GetLayout() const;

private:
    // Clusters that follow each other
    struct NPlace
    {
        quint32 cluster = 0; // 0 if there is no data
        quint64 size = 0;
    };

    void CheckNames() const;
    void SetGeometry(quint64 size);
    // Gives clusters to everything. Returns how many that are.
    [[nodiscard]] quint64 SetPlaces();
    [[nodiscard]] static quint64 GetFolderSize(const NPackNode& node);
    [[nodiscard]] quint64 CountClusters(quint64 bytes) const;

    void AddBoot();
    void AddTable();
    void AddPadded(const std::vector<quint8>& data);
    [[nodiscard]] std::vector<quint8> MakeFolder(const NPackNode& node) const;
    void AddItems(NByteBuilder& list, const NPackNode& node) const;

    NPackTree tree;
    NUpperCase letters;
    std::vector<NPlace> places; // by the index of the node
    NPlace bitmap;
    NPlace letterTable;
    quint32 clusterShift = 0; // from sectors to clusters
    quint64 clusterSize = 0;
    quint64 usedClusters = 0;
    quint32 clusterCount = 0;
    quint32 tableSectors = 0;
    quint32 dataSector = 0;
    quint64 sectorCount = 0;
    NPackLayout layout;
};

}
