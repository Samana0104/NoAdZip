#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// RPM packages: two headers, then a packed cpio archive
class NRpmFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
