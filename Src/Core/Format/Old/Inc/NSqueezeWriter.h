#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// A single file packed by the CP/M program SQ
class NSqueezeWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool CanPackMany() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
