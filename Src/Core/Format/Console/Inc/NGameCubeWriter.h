#pragma once

#include "NArchiveWriter.h"
#include "NPackLayout.h"

namespace NoAdZip
{

// Discs of the GameCube
class NGameCubeWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    [[nodiscard]] bool IsFolderRoot(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;

    // Uses the files of the slots of this writer. Packed discs have the same content.
    [[nodiscard]] static NPackLayout MakeLayout(const NPackJob& job, const NPackInput& input);
};

}
