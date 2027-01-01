#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Images of the file system HFSX, which is HFS+ with names that care about upper and lower case
class NHfsWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    [[nodiscard]] bool IsFolderRoot(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
