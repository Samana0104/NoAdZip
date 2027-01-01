#pragma once

#include "NModelWriter.h"

namespace NoAdZip
{

// DirectX (.x) as text
class NDirectXWriter final : public NModelWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
