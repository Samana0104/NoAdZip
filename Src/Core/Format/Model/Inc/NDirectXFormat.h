#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Models of the first versions of DirectX (.x), as text, as binary data, or packed
class NDirectXFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
