#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Disc images with the file systems ISO 9660 or UDF
class NIsoFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
