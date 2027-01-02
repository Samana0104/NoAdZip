#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Programs for .NET that hold all of their files in one
class NDotnetFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
