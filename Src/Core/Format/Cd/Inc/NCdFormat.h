#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Images of CDs with whole sectors: a list of tracks (cue, gdi) with files next to it, or a single file (bin, img)
class NCdFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
