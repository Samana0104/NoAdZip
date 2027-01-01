#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Cartridges, downloads, and programs of the 3DS. Extensions: cci is a cartridge, cia a download, cxi a program, cfa only files,
// and 3dsx a program for the Homebrew Launcher. 3ds belongs to 3D Studio.
class N3dsWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    [[nodiscard]] bool IsFolderRoot(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
