#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// CDs with a list of the tracks next to their sectors: .cue, .toc, and .gdi for the Dreamcast
class NCdWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
