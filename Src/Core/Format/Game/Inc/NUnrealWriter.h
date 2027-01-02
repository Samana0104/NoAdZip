#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// The packs of the Unreal Engine, and those of Quake and Chromium, which have the same extension
class NUnrealWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    [[nodiscard]] bool IsFolderRoot(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
