#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Packed images of PSP and PlayStation 2 discs (CSO, ZSO)
class NCsoFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
