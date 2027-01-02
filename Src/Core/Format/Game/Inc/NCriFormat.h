#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Packs of games with tools from CRI: files (cpk), and sounds (awb, acb)
class NCriFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
