#pragma once

#include "NAudioFormat.h"

namespace NoAdZip
{

// Sound in Ogg files. FLAC comes out as WAV, and other codecs only give their texts and pictures.
class NOggFormat final : public NAudioFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NAudioContent ReadContent(const NFileReaderPtr& file) const override;
};

}
