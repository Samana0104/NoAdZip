#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// ARC archives. The format has no folders, and names have up to 8 letters and 3 more.
class NArcWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
