#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// SQZ archives (.sqz) of MS-DOS
class NSqzFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
