#pragma once

#include "NModelWriter.h"

namespace NoAdZip
{

// Alembic (.abc), which film studios use to pass scenes between programs. It keeps the names of materials, but not their colors.
class NAlembicWriter final : public NModelWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
