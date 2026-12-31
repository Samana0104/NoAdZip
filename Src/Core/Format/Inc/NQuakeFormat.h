#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Packs of Quake, Half-Life, and Doom: PAK and the three kinds of WAD
class NQuakeFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
