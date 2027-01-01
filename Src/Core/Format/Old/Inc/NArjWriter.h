#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// ARJ archives in one volume
class NArjWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
