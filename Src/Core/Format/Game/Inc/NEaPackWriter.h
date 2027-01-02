#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Packs for older games of Electronic Arts, such as Command & Conquer (big)
class NEaPackWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    [[nodiscard]] bool IsFolderRoot(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
