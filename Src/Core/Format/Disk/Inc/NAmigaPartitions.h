#pragma once

#include "NDiskVolumes.h"

namespace NoAdZip
{

// The partition table of Amiga hard disks, a linked list of blocks
class NAmigaPartitions final
{
public:
    NAmigaPartitions() = delete;

    // Empty if the disk has none.
    [[nodiscard]] static std::vector<NDiskVolumes::NPartition> Read(const NFileReader& disk);
};

}
