#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Drawings that AutoCAD exports as text (.dxf). Only faces and lines are read.
class NDxfFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
