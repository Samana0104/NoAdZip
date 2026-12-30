#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Compound files of Windows: installers (.msi), old Office documents, and Hangul documents (.hwp)
class NCompoundFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
