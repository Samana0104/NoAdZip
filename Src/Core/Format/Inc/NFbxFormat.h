#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Autodesk FBX scenes, as binary data or as text
class NFbxFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
