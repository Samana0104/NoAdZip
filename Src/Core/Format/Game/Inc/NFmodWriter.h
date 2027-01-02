#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Lists of sounds for games that use FMOD (fsb). The sounds are stored without packing.
class NFmodWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
