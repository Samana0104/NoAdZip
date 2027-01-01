#pragma once

#include "NModelWriter.h"

namespace NoAdZip
{

// Scenes of film studios and Apple (.usda as text, .usd and .usdc as binary, and .usdz with the pictures inside)
class NUsdWriter final : public NModelWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
