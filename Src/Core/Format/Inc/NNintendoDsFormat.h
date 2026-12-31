#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Cartridges of the Nintendo DS and DSi
class NNintendoDsFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
