#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Sound in MP4 files. Apple Lossless keeps every sample, and AAC makes smaller files.
class NMp4Writer final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
