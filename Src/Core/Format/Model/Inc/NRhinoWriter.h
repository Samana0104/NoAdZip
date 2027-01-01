#pragma once

#include "NModelWriter.h"

namespace NoAdZip
{

// Rhino 3D (.3dm) with meshes, in the form that all versions since the second one read
class NRhinoWriter final : public NModelWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
