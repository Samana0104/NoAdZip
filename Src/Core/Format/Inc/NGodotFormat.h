#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Packs of the Godot engine (PCK), also inside of a program
class NGodotFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
