#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Avatars for virtual worlds: a glTF scene that also says which bone is which
class NVrmWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
