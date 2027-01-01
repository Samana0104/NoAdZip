#pragma once

#include "NModelWriter.h"

namespace NoAdZip
{

// Models for 3D printers (.amf). They have no pictures.
class NAmfWriter final : public NModelWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
