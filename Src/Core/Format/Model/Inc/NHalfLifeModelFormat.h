#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Models of Half-Life and its mods (.mdl)
class NHalfLifeModelFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
