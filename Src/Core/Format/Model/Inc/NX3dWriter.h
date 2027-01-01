#pragma once

#include "NModelWriter.h"

namespace NoAdZip
{

// Scenes for the web (.x3d, .x3dv, and the older .wrl)
class NX3dWriter final : public NModelWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
