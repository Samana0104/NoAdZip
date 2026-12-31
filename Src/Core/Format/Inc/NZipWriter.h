#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Zip with Deflate (or XZ for zipx), UTF-8 names, and Zip64 where it is needed. Encrypts with AES-256 in the way of WinZip.
class NZipWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool CanPackMany() const override;
    [[nodiscard]] bool CanEncrypt() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
