#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// The packs of Quake and Doom
class NQuakeWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    [[nodiscard]] bool IsFolderRoot(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;

    // The pack of Quake. Other games have different packs with the same extension.
    static void WritePak(const NPackJob& job, const NPackInput& input, NFileWriter& out);
};

}
