#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Packs of the KiriKiri engine (XP3), also inside of a program
class NXp3Format final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
