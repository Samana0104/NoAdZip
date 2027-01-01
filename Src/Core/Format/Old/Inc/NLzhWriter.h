#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// LHA archives with headers of level 2
class NLzhWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
