#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// WIM images with one image. The files are not packed, but files with the same data are stored once.
class NWimWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool CanPackMany() const override;
    [[nodiscard]] bool CanEncrypt() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
