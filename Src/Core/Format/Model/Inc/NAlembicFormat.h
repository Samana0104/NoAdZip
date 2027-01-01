#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Scenes that programs for films exchange, with the movement of every point (.abc). The first moment is read.
class NAlembicFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
