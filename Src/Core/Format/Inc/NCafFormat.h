#pragma once

#include "NAudioFormat.h"

namespace NoAdZip
{

// Sound in the Core Audio Format of Apple (.caf)
class NCafFormat final : public NAudioFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NAudioContent ReadContent(const NFileReaderPtr& file) const override;
};

}
