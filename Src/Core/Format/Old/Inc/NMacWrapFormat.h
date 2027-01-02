#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// One file of an old Mac with its resources, as bytes (MacBinary) or as text (BinHex). Shows the archive in it if there is one.
class NMacWrapFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
