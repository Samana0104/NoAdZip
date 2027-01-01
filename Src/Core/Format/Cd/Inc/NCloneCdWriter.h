#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// CDs for CloneCD (.ccd with .img)
class NCloneCdWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
