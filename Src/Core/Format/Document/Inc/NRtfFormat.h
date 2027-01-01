#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Rich text (.rtf): the text, the pictures, and the files that were put into it
class NRtfFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
