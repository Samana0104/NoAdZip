#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Containers of VeraCrypt and TrueCrypt (hc, tc) with AES. They look like random data, so only the name tells what they are.
class NVeraFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
