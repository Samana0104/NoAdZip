#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// The packs of games for the PlayStation 3, 4, and Vita (PSARC)
class NPsarcFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
