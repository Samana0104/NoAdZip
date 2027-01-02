#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Archives of StuffIt 1 to 4. The resources and the kind of a file come from the "._" file next to it.
class NStuffItWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;
};

}
