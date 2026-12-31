#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Models for the compiler of Valve games, as text (.smd)
class NValveTextFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
