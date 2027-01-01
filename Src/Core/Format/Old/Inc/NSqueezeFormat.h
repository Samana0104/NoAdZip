#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Single files packed by the CP/M and DOS program SQ (.?Q?)
class NSqueezeFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
