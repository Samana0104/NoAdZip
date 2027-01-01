#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// The packs of Diablo, StarCraft, and Warcraft, and the maps for them
class NMpqWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    [[nodiscard]] bool IsFolderRoot(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
