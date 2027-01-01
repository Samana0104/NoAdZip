#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Puts old Office documents and hwp files together again from the folder "streams" of an unpacked one.
class NCompoundWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    [[nodiscard]] bool IsFolderRoot(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
