#pragma once

#include "NAudioFormat.h"

namespace NoAdZip
{

// Sound of Shorten (.shn)
class NShortenFormat final : public NAudioFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NAudioContent ReadContent(const NFileReaderPtr& file) const override;
};

}
