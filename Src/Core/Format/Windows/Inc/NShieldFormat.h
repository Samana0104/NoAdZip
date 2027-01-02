#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Setup programs made with InstallShield, and the cabinets next to them
class NShieldFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
