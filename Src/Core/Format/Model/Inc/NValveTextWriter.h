#pragma once

#include "NModelWriter.h"

namespace NoAdZip
{

// Models for the tools of Half-Life and Source games (.smd)
class NValveTextWriter final : public NModelWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
