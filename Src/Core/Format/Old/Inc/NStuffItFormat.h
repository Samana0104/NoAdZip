#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// StuffIt archives (.sit), both forms, and programs that unpack themselves (.sea)
class NStuffItFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
