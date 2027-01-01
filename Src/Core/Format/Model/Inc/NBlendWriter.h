#pragma once

#include "NModelWriter.h"

namespace NoAdZip
{

// Blender (.blend), for version 2.80 and all later ones, with the pictures inside
class NBlendWriter final : public NModelWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
