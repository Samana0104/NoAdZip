#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// LZX archives of the Amiga (.lzx)
class NAmigaLzxFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
