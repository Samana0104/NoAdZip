#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Archives of Compact Pro for old Macs (.cpt)
class NCompactProFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
