#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// ACE archives. The files are stored, because the compression of ACE belongs to its authors.
class NAceWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
