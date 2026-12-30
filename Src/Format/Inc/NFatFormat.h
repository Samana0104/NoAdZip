#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Images of floppy disks, memory cards, and hard disks with a FAT file system (.img, .ima, .st)
class NFatFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
