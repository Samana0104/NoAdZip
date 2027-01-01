#pragma once

#include "NModelWriter.h"

namespace NoAdZip
{

// MilkShape 3D (.ms3d)
class NMilkshapeWriter final : public NModelWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
