#pragma once

#include "NAudioFormat.h"

namespace NoAdZip
{

// A stream of AAC without a container (.aac)
class NAacFormat final : public NAudioFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NAudioContent ReadContent(const NFileReaderPtr& file) const override;
};

}
