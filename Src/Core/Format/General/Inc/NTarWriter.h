#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Tar archives, stored or packed as a whole (tar.gz, tar.xz, and so on)
class NTarWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool CanPackMany() const override;
    [[nodiscard]] bool CanEncrypt() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
