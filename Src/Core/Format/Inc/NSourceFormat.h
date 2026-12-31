#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Packs of games by Valve (VPK) and addons of Garry's Mod (GMA)
class NSourceFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
