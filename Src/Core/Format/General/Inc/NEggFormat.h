#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// EGG archives of ALZip, also solid and split ones
class NEggFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
