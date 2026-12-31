#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Models of Quake 1 to 3 and of games that are built on them (.mdl, .md2, .md3). Each step of the movement is a mesh.
class NQuakeModelFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
