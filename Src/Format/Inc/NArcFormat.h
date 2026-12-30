#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Archives of the DOS programs ARC, PKARC, and PAK
class NArcFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
