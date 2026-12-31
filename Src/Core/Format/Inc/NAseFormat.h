#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Scenes that 3ds Max exports as text (.ase)
class NAseFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
