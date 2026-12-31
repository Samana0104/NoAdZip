#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Packed disk images of macOS. Shows the files of the volumes inside.
class NDmgFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
