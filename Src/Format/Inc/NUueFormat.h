#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Text files with encoded files in them (.uue)
class NUueFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
