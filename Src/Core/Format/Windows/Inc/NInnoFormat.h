#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Setup programs made with Inno Setup
class NInnoFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
