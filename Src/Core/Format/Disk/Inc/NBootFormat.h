#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Images that start Android. boot.txt keeps the values of the header, so that the image can be made again.
class NBootFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
