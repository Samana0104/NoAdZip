#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Games and programs for the Nintendo 3DS: cartridges (3ds), downloads (cia), and homebrew (3dsx).
// Encrypted ones need keys of the console, which the user has to give (N3dsCipher).
class N3dsFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
