#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Polygon File Format, which 3D scanners write: a list of points and faces with any values
class NPlyFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
