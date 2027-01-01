#pragma once

#include "NModelWriter.h"

namespace NoAdZip
{

// Drawings for AutoCAD (.dxf). Each shape is a layer, and the colors are the nearest ones of its list.
class NDxfWriter final : public NModelWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
