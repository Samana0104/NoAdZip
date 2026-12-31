#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Packs of the Ren'Py engine (RPA)
class NRenpyFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
