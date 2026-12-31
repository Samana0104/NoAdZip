#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Images of CDs from Nero (.nrg)
class NNeroFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
