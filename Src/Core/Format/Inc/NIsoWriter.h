#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// ISO 9660 disc images with the long names of Rock Ridge and Joliet
class NIsoWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool CanPackMany() const override;
    [[nodiscard]] bool CanEncrypt() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
