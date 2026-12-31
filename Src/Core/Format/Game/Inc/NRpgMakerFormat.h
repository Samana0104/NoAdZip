#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Encrypted packs of RPG Maker XP, VX, and VX Ace. The key is in the pack.
class NRpgMakerFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
