#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Installers of Windows. They copy the files to a folder of the user, which needs no administrator, and can be uninstalled.
class NMsiWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    [[nodiscard]] bool IsFolderRoot(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
