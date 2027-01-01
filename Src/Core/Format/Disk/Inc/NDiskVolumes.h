#pragma once

#include "NArchiveReader.h"
#include "NFileReader.h"

namespace NoAdZip
{

// Finds the file systems on a disk, so that their files can be shown instead of the disk.
class NDiskVolumes final
{
public:
    struct NPartition
    {
        int number = 0;
        quint64 offset = 0;
        quint64 size = 0;
    };

    struct NNamedVolume
    {
        QString name;
        NFileReaderPtr data;
    };

    NDiskVolumes() = delete;

    // Shows the files of all partitions, each in a folder of its own if there are several.
    // Partitions with an unknown file system become image files.
    [[nodiscard]] static NArchiveReaderPtr OpenPartitions(const NFileReaderPtr& disk, const std::vector<NPartition>& partitions);
    // The same for volumes that are not in one piece
    [[nodiscard]] static NArchiveReaderPtr OpenVolumes(const std::vector<NNamedVolume>& volumes);
    // Shows the files on a disk that is stored in another format, or the disk as one file if nothing is known about it.
    // crc: of the whole disk. It is only checked for the disk as a file, because opening it must not read everything.
    [[nodiscard]] static NArchiveReaderPtr OpenDisk(const NFileReaderPtr& disk, std::optional<quint32> crc);
};

}
