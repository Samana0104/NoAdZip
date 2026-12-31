#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Programs and libraries of macOS and iOS (Mach-O). The entries are their sections, in one folder for each processor in universal files.
class NMachFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
