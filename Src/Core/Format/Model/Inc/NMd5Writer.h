#pragma once

#include "NModelWriter.h"

namespace NoAdZip
{

// Doom 3 (.md5mesh), with one joint that holds everything
class NMd5Writer final : public NModelWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
