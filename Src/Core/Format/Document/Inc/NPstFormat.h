#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// The data files of Outlook. Every mail becomes a file that other mail programs can open.
class NPstFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
