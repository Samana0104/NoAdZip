#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

class NShortSound;

// ADX, the sound of games with tools from CRI
class NAdxWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool CanPackMany() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;

    // For packs of sounds
    [[nodiscard]] static quint64 GetSize(const NShortSound& sound);
    static void WriteSound(const NShortSound& sound, const NPackMonitor& monitor, NByteSink& out);
};

}
