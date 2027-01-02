#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Data about languages for the ICU library (icudtl.dat), which comes with many programs
class NIcuFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
