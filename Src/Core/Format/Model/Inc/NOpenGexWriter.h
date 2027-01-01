#pragma once

#include "NModelWriter.h"

namespace NoAdZip
{

// Open Game Engine Exchange (.ogex)
class NOpenGexWriter final : public NModelWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
