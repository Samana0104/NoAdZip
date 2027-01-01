#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Inter-Quake Models (.iqm), which open source games use
class NIqmFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
