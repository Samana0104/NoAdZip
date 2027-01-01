#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// CDs for DiscJuggler (.cdi)
class NDiscJugglerWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
