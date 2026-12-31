#pragma once

#include "NAudioFormat.h"

namespace NoAdZip
{

// Sound of True Audio (.tta)
class NTtaFormat final : public NAudioFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NAudioContent ReadContent(const NFileReaderPtr& file) const override;
};

}
