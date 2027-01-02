#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Sounds for games that use Wwise: one sound (wem), or a bank of them (bnk). Sounds of Wwise stay as they are, and all others are
// stored without packing, because the codes of its Vorbis are not public.
class NWwiseWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool CanPackMany() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;

    // A pack of banks and sounds (pck), which has the same suffix as the packs of Godot
    static void WritePack(const NPackJob& job, const NPackInput& input, NFileWriter& out);

private:
    static void WriteBank(const NPackJob& job, const NPackInput& input, NFileWriter& out);
};

}
