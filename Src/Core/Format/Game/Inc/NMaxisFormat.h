#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Packs of The Sims, SimCity 4, and Spore (package, dat). The files have numbers instead of names.
class NMaxisFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
