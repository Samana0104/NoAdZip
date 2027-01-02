#pragma once

#include "NFileReader.h"

namespace NoAdZip
{

// Partitions that hold another partition: encrypted ones, and mirrors of Linux (RAID 1)
class NWrappedDisk final
{
public:
    NWrappedDisk() = delete;

    [[nodiscard]] static bool IsMatch(const NFileReader& file);

    // Returns what is inside, also of several layers, or the file itself.
    [[nodiscard]] static NFileReaderPtr Open(const NFileReaderPtr& file);
};

}
