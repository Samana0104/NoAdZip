#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Scenes of 3D Studio for DOS, which many old games and models use (.3ds). Not related to the console.
class N3dStudioFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
