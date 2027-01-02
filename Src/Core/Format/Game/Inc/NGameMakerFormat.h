#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Data of games made with GameMaker (data.win, audiogroup1.dat). Pictures come out as PNG, sounds as they are, and the other parts as in the file.
class NGameMakerFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
