#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Images of discs from Alcohol 120%: a list (.mds) with the sectors next to it (.mdf)
class NMediaDescriptorFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
