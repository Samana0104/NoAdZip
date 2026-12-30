#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// A single packed file: .gz, .xz, and so on
class NStreamWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool CanPackMany() const override;
    [[nodiscard]] bool CanEncrypt() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
