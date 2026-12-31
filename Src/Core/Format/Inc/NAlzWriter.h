#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// ALZ with Deflate. The format has no place for links and for letters outside of the Korean code page.
class NAlzWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool CanPackMany() const override;
    [[nodiscard]] bool CanEncrypt() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
