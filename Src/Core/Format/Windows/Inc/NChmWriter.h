#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Help files of Windows, packed with LZX. The first page is index.htm, or the first one there is.
class NChmWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
