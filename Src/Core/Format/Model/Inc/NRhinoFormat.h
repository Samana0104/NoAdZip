#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Rhino 3D models (.3dm). Curved surfaces are only read as the meshes that Rhino stores with them.
class NRhinoFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
