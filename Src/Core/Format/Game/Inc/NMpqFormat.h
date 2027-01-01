#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Packs of games by Blizzard (MPQ), from Diablo to World of Warcraft
class NMpqFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
