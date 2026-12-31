#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// ZPAQ archives. Shows the newest version of each file.
class NZpaqFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
