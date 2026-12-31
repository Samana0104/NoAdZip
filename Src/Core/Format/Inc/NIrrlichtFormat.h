#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Meshes of the Irrlicht engine (.irrmesh), an XML format
class NIrrlichtFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
