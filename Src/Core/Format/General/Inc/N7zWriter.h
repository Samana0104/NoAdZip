#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// 7z with LZMA2. Encrypts with AES-256, and also hides the names then.
class N7zWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool CanPackMany() const override;
    [[nodiscard]] bool CanEncrypt() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
