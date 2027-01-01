#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// UBI, which divides flash memory into volumes. Most of them have UBIFS or SquashFS inside.
class NUbiFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
