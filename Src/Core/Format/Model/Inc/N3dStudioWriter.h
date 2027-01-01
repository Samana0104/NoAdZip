#pragma once

#include "NModelWriter.h"

namespace NoAdZip
{

// 3D Studio (.3ds)
class N3dStudioWriter final : public NModelWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
