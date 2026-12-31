#pragma once

#include "NAudioFormat.h"

namespace NoAdZip
{

// Sound of Monkey's Audio (.ape), since version 3.80
class NMonkeyFormat final : public NAudioFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NAudioContent ReadContent(const NFileReaderPtr& file) const override;
};

}
