#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Packs of the Unreal Engine (PAK). Encrypted packs need the key of the game as the password.
class NUnrealFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
