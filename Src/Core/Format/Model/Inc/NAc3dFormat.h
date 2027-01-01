#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Models of AC3D (.ac, .acc), which FlightGear and racing games use
class NAc3dFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
