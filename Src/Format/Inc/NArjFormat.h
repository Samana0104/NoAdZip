#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// ARJ archives, also split ones (.arj, .a01, .a02 ...)
class NArjFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
