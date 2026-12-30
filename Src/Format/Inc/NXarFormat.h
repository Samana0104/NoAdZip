#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// xar archives, which macOS uses for installer packages
class NXarFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
