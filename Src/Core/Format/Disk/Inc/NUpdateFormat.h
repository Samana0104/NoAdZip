#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// payload.bin in the updates of Android: the images of all partitions in packed pieces
class NUpdateFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
