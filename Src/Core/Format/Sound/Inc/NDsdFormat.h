#pragma once

#include "NAudioFormat.h"

namespace NoAdZip
{

// The sound of SACDs in files of its own (.dsf, .dff)
class NDsdFormat final : public NAudioFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NAudioContent ReadContent(const NFileReaderPtr& file) const override;
};

}
