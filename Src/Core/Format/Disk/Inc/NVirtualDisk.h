#pragma once

#include "NDiskMap.h"

namespace NoAdZip
{

// Opens the disks of virtual machines. A disk can be based on another file, whose name is in the image.
class NVirtualDisk final
{
public:
    static constexpr quint64 SECTOR_SIZE = 512;

    NVirtualDisk() = delete;

    [[nodiscard]] static bool IsMatch(const NFileReader& file);
    // depth: how many disks are based on this one
    [[nodiscard]] static NDiskMap Read(const NFileReaderPtr& file, unsigned depth = 0);
    // Opens the file that an image is based on. Throws MISSING_VOLUME if it is not next to the image.
    [[nodiscard]] static NFileReaderPtr OpenBase(const NFileReader& file, const QString& name, unsigned depth);
    // The number of blocks in a disk. Throws DAMAGED if the sizes make no sense.
    [[nodiscard]] static quint64 CountBlocks(quint64 size, quint64 blockSize);
};

}
