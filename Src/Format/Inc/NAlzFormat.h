#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// ALZ archives of ALZip, also split ones
class NAlzFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
