#pragma once

#include "NByteBuilder.h"
#include "NPackLayout.h"
#include "NPackTree.h"

namespace NoAdZip
{

// Makes a volume with FAT12, FAT16 or FAT32, depending on its size.
class NFatLayout final
{
public:
    struct NOptions
    {
        quint64 size = 0;         // of the volume. It gets larger if the files need more, and 0 is as small as possible.
        quint64 start = 0;        // on the disk
        bool canBeFloppy = false; // uses the size of a floppy disk if the files fit
    };

    // The items have to live as long as this.
    NFatLayout(const QList<NPackItem>& items, const NOptions& options);

    [[nodiscard]] const NPackLayout& GetLayout() const;
    [[nodiscard]] bool IsFat32() const;

    static constexpr quint32 SECTOR_SIZE = 512;

private:
    enum class NKind
    {
        FAT12,
        FAT16,
        FAT32
    };

    struct NGeometry
    {
        NKind kind = NKind::FAT16;
        quint32 sectorCount = 0;
        quint32 clusterSectors = 1;
        quint32 reservedSectors = 1;
        quint32 tableSectors = 0;
        quint32 rootEntries = 0; // FAT32 keeps the top folder in clusters
        quint8 media = 0xF8;
        quint16 trackSectors = 63;
        quint16 headCount = 255;

        [[nodiscard]] quint32 GetFirstDataSector() const;
        [[nodiscard]] quint32 GetClusterCount() const;
        [[nodiscard]] quint32 GetClusterSize() const;
    };

    struct NFolder
    {
        std::vector<QByteArray> shortNames;          // of the children
        std::vector<std::vector<quint16>> longNames; // empty where the short name is enough
        quint64 size = 0;
    };

    void SetNames();
    // Finds the smallest geometry that has room for everything.
    void SetGeometry(const NOptions& options);
    [[nodiscard]] static NGeometry MakeGeometry(quint64 sectorCount);
    [[nodiscard]] static std::vector<NGeometry> GetFloppies();
    [[nodiscard]] bool Fits(const NGeometry& geometry) const;
    [[nodiscard]] quint64 GetSize(const NPackNode& node) const;
    void SetClusters();

    void AddBootSectors(const NOptions& options);
    void AddTables();
    void AddFolder(const NPackNode& node);
    void AddEntry(NByteBuilder& list, const QByteArray& shortName, const NPackNode& node, bool isParentLink) const;
    static void AddLongName(NByteBuilder& list, const std::vector<quint16>& name, const QByteArray& shortName);

    NPackTree tree;
    std::vector<NFolder> folders; // by the index of the node
    std::vector<quint32> clusters;
    NGeometry geometry;
    quint32 usedClusters = 0;
    NPackLayout layout;
};

}
