#pragma once

#include "NModelWriter.h"

namespace NoAdZip
{

// Autodesk FBX (.fbx) with the pictures inside
class NFbxWriter final : public NModelWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
