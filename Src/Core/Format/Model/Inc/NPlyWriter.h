#pragma once

#include "NModelWriter.h"

namespace NoAdZip
{

// Shapes with colors from scanners (.ply)
class NPlyWriter final : public NModelWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
