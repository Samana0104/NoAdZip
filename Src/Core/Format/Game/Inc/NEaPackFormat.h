#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Packs of older games of Electronic Arts, such as Command & Conquer (big)
class NEaPackFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
