#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Encrypts one file with a password, so that GnuPG and others can open it.
class NPgpWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool CanPackMany() const override;
    [[nodiscard]] bool CanEncrypt() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
