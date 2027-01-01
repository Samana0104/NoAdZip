#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// ZPAQ archives in the form of a backup: files are cut into fragments, and equal ones are stored only once.
class NZpaqWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool CanEncrypt() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
