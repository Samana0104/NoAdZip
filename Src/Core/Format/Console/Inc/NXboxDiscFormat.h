#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Discs of the Xbox and the Xbox 360
class NXboxDiscFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
