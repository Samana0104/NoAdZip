#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// ar archives: Debian packages and static libraries
class NArFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
