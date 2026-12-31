#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// The Open Game Engine Exchange format (.ogex)
class NOpenGexFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
