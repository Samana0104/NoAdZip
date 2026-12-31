#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// ACE archives of version 1 and 2, also split ones (.ace, .c00, .c01 ...)
class NAceFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
