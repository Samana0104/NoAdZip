#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// The packs of RPG Maker XP, VX, and VX Ace
class NRpgMakerWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsFolderRoot(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
