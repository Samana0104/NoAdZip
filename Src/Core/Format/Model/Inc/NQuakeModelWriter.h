#pragma once

#include "NModelWriter.h"

namespace NoAdZip
{

// Models of Quake (.mdl, .md2, and .md3) and Half-Life (.mdl), which stand still
class NQuakeModelWriter final : public NModelWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
