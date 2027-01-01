#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// UBI images for flash memory. The files go into a volume with UBIFS. If there are images of file systems instead, each one becomes a volume.
class NUbiWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    [[nodiscard]] bool IsFolderRoot(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
