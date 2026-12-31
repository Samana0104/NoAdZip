#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Models of Blitz3D (.b3d)
class NBlitzFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
