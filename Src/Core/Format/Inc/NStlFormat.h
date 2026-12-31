#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// STL models, the triangles that 3D printers use, as binary data or as text
class NStlFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
