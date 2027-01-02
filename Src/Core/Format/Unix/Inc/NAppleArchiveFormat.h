#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Apple Archives that are not packed. The others start like any packed stream.
class NAppleArchiveFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
