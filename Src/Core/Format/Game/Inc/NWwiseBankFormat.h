#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Sounds of games that use Wwise: banks (bnk), and packs of banks and sounds (pck)
class NWwiseBankFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
