#pragma once

#include "NModelWriter.h"

namespace NoAdZip
{

// Draco (.drc) from Google. It is not packed as small as possible, but nothing gets lost.
class NDracoWriter final : public NModelWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
