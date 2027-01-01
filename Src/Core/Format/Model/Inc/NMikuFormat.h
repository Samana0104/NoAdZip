#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Characters of MikuMikuDance (.pmx, .pmd)
class NMikuFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
