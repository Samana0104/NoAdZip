#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Files as text, for old mail programs. Folders are left out.
class NUueWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
