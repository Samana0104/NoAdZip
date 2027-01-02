#pragma once

#include "NDiskVolumes.h"

namespace NoAdZip
{

// Volumes of Linux that can lie on several partitions (LVM 2)
class NVolumeGroup final
{
public:
    NVolumeGroup() = delete;

    // True if the partition belongs to a group.
    [[nodiscard]] static bool IsMember(const NFileReader& file);

    // All volumes on these partitions, which may belong to several groups.
    // Volumes that need other disks or are of a kind that cannot be read are in the list too, with the reason.
    [[nodiscard]] static std::vector<NDiskVolumes::NNamedVolume> Open(const std::vector<NFileReaderPtr>& members);
};

}
