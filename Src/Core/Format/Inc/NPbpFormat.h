#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Programs for the PSP (PBP), which can contain a PlayStation game
class NPbpFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
