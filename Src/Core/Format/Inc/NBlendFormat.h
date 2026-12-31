#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Blender scenes of all versions, also when they are packed with gzip or Zstandard
class NBlendFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
