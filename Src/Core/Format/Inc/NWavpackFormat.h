#pragma once

#include "NAudioFormat.h"

namespace NoAdZip
{

// Sound of WavPack (.wv), also with the bits of an SACD. Lossy files are unpacked without their correction file (.wvc).
class NWavpackFormat final : public NAudioFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NAudioContent ReadContent(const NFileReaderPtr& file) const override;
};

}
