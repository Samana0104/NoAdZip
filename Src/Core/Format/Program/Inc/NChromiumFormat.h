#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Resources of Chromium and of the programs that contain it (PAK): texts, pages, and pictures with numbers as names
class NChromiumFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
