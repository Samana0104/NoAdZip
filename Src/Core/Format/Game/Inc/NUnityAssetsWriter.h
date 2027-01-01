#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// The files with the assets of Unity. Pictures become textures, and everything else a text, which scripts can read as bytes.
class NUnityAssetsWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
