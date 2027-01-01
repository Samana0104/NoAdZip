#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

class NSoundInput;

// Sound in Ogg files, packed with Vorbis or Opus
class NOggWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;

private:
    static void WriteVorbis(const NPackJob& job, const NSoundInput& sound, NFileWriter& out);
    static void WriteOpus(const NPackJob& job, const NSoundInput& sound, NFileWriter& out);
};

}
