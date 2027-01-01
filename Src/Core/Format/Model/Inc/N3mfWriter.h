#pragma once

#include "NModelWriter.h"

namespace NoAdZip
{

// Models for 3D printers (.3mf): a zip file with the shapes as XML
class N3mfWriter final : public NModelWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
