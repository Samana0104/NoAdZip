#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Packs of games in the language Jai (package), with files that are not packed
class NJaiFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
