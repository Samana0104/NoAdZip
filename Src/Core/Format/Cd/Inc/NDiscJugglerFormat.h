#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Images of CDs from DiscJuggler (.cdi)
class NDiscJugglerFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
