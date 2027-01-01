#pragma once

#include "NModelWriter.h"

namespace NoAdZip
{

// OGRE (.mesh, and .mesh.xml for its tools), with the materials in a .material file
class NOgreWriter final : public NModelWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
