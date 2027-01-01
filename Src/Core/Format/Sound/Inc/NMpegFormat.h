#pragma once

#include "NAudioFormat.h"

namespace NoAdZip
{

// Sound of MP3, and of its older relatives MP1 and MP2
class NMpegFormat final : public NAudioFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NAudioContent ReadContent(const NFileReaderPtr& file) const override;
};

}
