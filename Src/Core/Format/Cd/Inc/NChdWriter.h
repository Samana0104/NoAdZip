#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Packed discs and hard disks for MAME (.chd)
class NChdWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
