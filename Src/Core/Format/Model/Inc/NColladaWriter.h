#pragma once

#include "NModelWriter.h"

namespace NoAdZip
{

// Scenes for many 3D programs (.dae)
class NColladaWriter final : public NModelWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
