#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Models of MilkShape 3D (.ms3d)
class NMilkshapeFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
