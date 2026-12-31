#pragma once

#include "NAudioFormat.h"

namespace NoAdZip
{

// Sound in MP4 files, such as the songs of iTunes (.m4a, .m4b). Files with moving pictures are left out.
class NMp4Format final : public NAudioFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NAudioContent ReadContent(const NFileReaderPtr& file) const override;
};

}
