#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Images of APFS containers of macOS, without encryption
class NApfsFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
