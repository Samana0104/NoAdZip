#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Images of floppy disks and other disks, without a container. The files are in FAT volumes.
class NFatWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    [[nodiscard]] bool IsFolderRoot(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
