#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Images of Super Audio CDs (.iso). Each track comes out as a DSF file.
class NSacdFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
