#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// LZX archives of the Amiga with stored files
class NAmigaLzxWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
