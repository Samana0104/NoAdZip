#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// The facts about a game for the PlayStation, such as its title (PARAM.SFO), as a table
class NParamFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
