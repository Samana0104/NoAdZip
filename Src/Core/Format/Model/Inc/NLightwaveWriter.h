#pragma once

#include "NModelWriter.h"

namespace NoAdZip
{

// LightWave 3D (.lwo) and Modo (.lxo)
class NLightwaveWriter final : public NModelWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
