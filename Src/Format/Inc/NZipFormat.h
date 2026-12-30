#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// zip archives, and the many other file types that are zip archives inside.
// Register this last: it also accepts files that end with a zip archive, and another format may contain one.
class NZipFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
