#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Extensions for Chrome: a zip file behind a signature. Each new file has a key of its own, and so another ID.
class NCrxWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    [[nodiscard]] bool IsFolderRoot(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
