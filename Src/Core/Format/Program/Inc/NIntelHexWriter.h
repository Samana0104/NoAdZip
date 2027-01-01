#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Memory images as text, for programming chips. Files with a hexadecimal number as their name go to that address.
class NIntelHexWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
