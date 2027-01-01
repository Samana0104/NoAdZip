#pragma once

#include "NModelWriter.h"

namespace NoAdZip
{

// Simple shapes for geometry programs (.off)
class NOffWriter final : public NModelWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
