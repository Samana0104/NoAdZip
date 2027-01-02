#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Packs of Danganronpa V3 (spc)
class NSpikeFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
