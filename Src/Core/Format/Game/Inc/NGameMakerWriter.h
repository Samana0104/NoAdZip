#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Sounds for games made with GameMaker, and the data of ICU, which has the same extension
class NGameMakerWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
