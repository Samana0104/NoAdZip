#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Packs in two kinds with the same suffix: for The Sims 4 and for games in the language Jai (package)
class NMaxisWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    [[nodiscard]] bool IsFolderRoot(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
