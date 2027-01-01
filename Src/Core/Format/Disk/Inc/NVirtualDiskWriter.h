#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Disks of virtual machines, made from an image or from files. Empty parts take no space.
class NVirtualDiskWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    [[nodiscard]] bool IsFolderRoot(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
