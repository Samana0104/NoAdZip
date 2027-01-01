#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// cpio archives, stored or packed as a whole
class NCpioWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
