#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// ZOO archives. The format has no place for empty folders and for links.
class NZooWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
