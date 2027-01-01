#pragma once

#include "NModelWriter.h"

namespace NoAdZip
{

// 3ds Max as text (.ase)
class NAseWriter final : public NModelWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
