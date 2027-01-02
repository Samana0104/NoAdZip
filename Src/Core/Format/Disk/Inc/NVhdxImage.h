#pragma once

#include "NDiskMap.h"

namespace NoAdZip
{

// Newer disks of Hyper-V (vhdx)
class NVhdxImage final
{
public:
    NVhdxImage() = delete;

    [[nodiscard]] static bool IsMatch(const QByteArray& head);
    [[nodiscard]] static NDiskMap Read(const NFileReaderPtr& file, unsigned depth);
};

}
