#pragma once

#include "NAudioFormat.h"

namespace NoAdZip
{

// ADX, the older sound of games with tools from CRI
class NAdxFormat final : public NAudioFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NAudioContent ReadContent(const NFileReaderPtr& file) const override;
};

}
