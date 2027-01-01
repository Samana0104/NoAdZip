#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// RAR archives of all versions since 1.5, also split and self-extracting ones
class NRarFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
