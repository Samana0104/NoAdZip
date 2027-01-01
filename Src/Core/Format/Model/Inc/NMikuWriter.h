#pragma once

#include "NModelWriter.h"

namespace NoAdZip
{

// MikuMikuDance (.pmx, and the older .pmd), with one bone that holds everything
class NMikuWriter final : public NModelWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
