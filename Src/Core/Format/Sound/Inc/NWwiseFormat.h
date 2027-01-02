#pragma once

#include "NAudioFormat.h"

namespace NoAdZip
{

// Single sounds of Wwise (wem), a tool for sound in games
class NWwiseFormat final : public NAudioFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NAudioContent ReadContent(const NFileReaderPtr& file) const override;
};

}
