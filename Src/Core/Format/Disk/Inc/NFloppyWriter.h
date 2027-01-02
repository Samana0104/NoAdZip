#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Floppy disks for DiskCopy, the Atari ST (MSA) and the Amiga (DMS). The input is the image of a disk, or files for a new one.
class NFloppyWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsFolderRoot(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
