#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Programs and libraries of Windows (exe, dll and so on). The entries are their resources (icons, pictures, texts and others) and sections.
class NPeFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
