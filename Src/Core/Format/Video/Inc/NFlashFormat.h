#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Flash movies (swf). Shows the pictures, sounds, and data in them, and the movie without packing.
class NFlashFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
