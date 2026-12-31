#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Packs of games by Bethesda: BSA from Morrowind to Skyrim, and BA2 from Fallout 4 on
class NBethesdaFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
