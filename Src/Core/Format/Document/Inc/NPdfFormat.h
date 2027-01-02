#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// PDF files: the text, the pictures, the fonts, and the attached files
class NPdfFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
