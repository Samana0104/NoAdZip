#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Sound of the Free Lossless Audio Codec (.flac)
class NFlacWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
