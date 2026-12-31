#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Scenes for web pages: VRML 2 (.wrl), and X3D as XML or as text (.x3d, .x3dv)
class NX3dFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
