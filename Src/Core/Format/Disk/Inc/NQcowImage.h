#pragma once

#include "NDiskMap.h"

namespace NoAdZip
{

// Disks of QEMU (qcow2, qcow)
class NQcowImage final
{
public:
    NQcowImage() = delete;

    [[nodiscard]] static bool IsMatch(const QByteArray& head);
    [[nodiscard]] static NDiskMap Read(const NFileReaderPtr& file, unsigned depth);
};

}
