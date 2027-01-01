#pragma once

#include "NModelWriter.h"

namespace NoAdZip
{

// Inter-Quake Model (.iqm)
class NIqmWriter final : public NModelWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
