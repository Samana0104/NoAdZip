#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// One packed stream: .gz, .bz2, .xz and so on. If it holds a tar or cpio archive, that is opened directly.
class NStreamFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
