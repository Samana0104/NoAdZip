#pragma once

#include "NDiskMap.h"

namespace NoAdZip
{

// Disks of VMware (vmdk), in one file or split into several
class NVmdkImage final
{
public:
    NVmdkImage() = delete;

    [[nodiscard]] static bool IsMatch(const QByteArray& head);
    [[nodiscard]] static NDiskMap Read(const NFileReaderPtr& file, unsigned depth);
};

}
