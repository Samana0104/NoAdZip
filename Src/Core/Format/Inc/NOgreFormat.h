#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Meshes of the Ogre engine, as binary data (.mesh) or as XML (.mesh.xml)
class NOgreFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
