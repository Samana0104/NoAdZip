#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// SquashFS images (.squashfs, .snap), also inside AppImage programs
class NSquashFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
