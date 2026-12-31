#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Programs and libraries of Linux and other Unix systems. The entries are their sections.
class NElfFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
