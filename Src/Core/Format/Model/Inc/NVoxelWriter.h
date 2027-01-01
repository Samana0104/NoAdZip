#pragma once

#include "NModelWriter.h"

namespace NoAdZip
{

// MagicaVoxel (.vox): the shape becomes cubes
class NVoxelWriter final : public NModelWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
