#pragma once

#include <QByteArray>
#include <QSet>

#include "NFileReader.h"
#include "NPackedReader.h"

namespace NoAdZip
{

// Reads one FAT12, FAT16, or FAT32 file system.
class NFatParser final
{
public:
    // start: where the file system is in the image
    NFatParser(NFileReaderPtr file, quint64 start);

    // Checks the fields at the start of the file system. There is no magic number.
    [[nodiscard]] static bool IsMatch(const NFileReader& file, quint64 start);
    // Returns where the file systems are: at 0, or in the partitions of a hard disk.
    [[nodiscard]] static std::vector<quint64> FindAll(const NFileReader& file);

    // Adds all files. prefix: a folder for them, or empty
    void AddTo(NPackedReader& reader, const QString& prefix);

private:
    enum class NKind
    {
        FAT12,
        FAT16,
        FAT32
    };
    struct NLayout
    {
        NKind kind = NKind::FAT12;
        quint64 clusterSize = 0;
        quint64 tableOffset = 0;
        quint64 tableSize = 0;
        quint64 rootOffset = 0; // FAT12 and FAT16
        quint64 rootSize = 0;
        quint32 rootCluster = 0; // FAT32
        quint64 dataOffset = 0;
        quint64 clusterCount = 0;
        quint64 totalSize = 0;
        quint8 media = 0;
    };

    // Returns nullopt if the fields make no sense.
    [[nodiscard]] static std::optional<NLayout> ReadLayout(const NFileReader& file, quint64 start);
    // Returns nullopt at the end of a chain.
    [[nodiscard]] std::optional<quint32> GetNextCluster(quint32 cluster) const;
    [[nodiscard]] std::vector<NExtent> GetExtents(quint32 firstCluster, quint64 size) const;
    [[nodiscard]] QByteArray ReadDirectoryData(quint32 firstCluster) const;
    void ReadDirectory(NPackedReader& reader, const QByteArray& data, const QString& prefix, int depth);
    [[nodiscard]] static QString GetShortName(const QByteArray& item);

    NFileReaderPtr file;
    quint64 start = 0;
    NLayout layout;
    QByteArray table;
    QSet<quint32> visited; // directories, to find loops
};

}
