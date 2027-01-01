#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// The sound of an SACD: DSF and DFF
class NDsdWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
