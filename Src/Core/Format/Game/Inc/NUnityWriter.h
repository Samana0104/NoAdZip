#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Asset bundles of Unity with files that are assets already
class NUnityWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
