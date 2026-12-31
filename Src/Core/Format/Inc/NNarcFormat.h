#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Packs in games for the Nintendo DS
class NNarcFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
