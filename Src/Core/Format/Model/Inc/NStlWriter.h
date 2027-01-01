#pragma once

#include "NModelWriter.h"

namespace NoAdZip
{

// Shapes for 3D printers (.stl)
class NStlWriter final : public NModelWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
