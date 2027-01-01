#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// SQZ archives with stored files
class NSqzWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
