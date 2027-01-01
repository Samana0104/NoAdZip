#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Images of CDs from CloneCD: a list (.ccd) with the sectors next to it (.img)
class NCloneCdFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
