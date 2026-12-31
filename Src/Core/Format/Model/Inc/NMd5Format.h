#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Models of Doom 3 and Quake 4 (.md5mesh)
class NMd5Format final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
