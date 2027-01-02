#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Books for Kindle and Palm computers, and other databases of Palm computers
class NMobiFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
