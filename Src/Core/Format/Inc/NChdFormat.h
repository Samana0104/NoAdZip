#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Disc images of MAME (CHD), which can hold CDs, DVDs, and hard disks
class NChdFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
