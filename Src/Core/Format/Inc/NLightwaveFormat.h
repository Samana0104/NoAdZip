#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Objects of LightWave 3D (.lwo)
class NLightwaveFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
