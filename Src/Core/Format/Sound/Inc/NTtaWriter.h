#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Sound of True Audio (.tta)
class NTtaWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
