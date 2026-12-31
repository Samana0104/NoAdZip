#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Meshes of the Object File Format (.off), a short text format of the Geometry Center
class NOffFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
