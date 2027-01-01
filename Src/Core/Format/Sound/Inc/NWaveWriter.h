#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Sound that is not packed: WAV, RF64, Sony Wave64, AIFF, the sound of Sun and NeXT, and the Core Audio Format
class NWaveWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
