#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Encrypts a file for AES Crypt. It writes version 2, because older programs cannot read 3.
class NAesCryptWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool CanPackMany() const override;
    [[nodiscard]] bool CanEncrypt() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
