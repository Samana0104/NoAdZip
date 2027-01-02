#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Setup programs that were made with WiX, which keep several packages in cabinets
class NBurnFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
