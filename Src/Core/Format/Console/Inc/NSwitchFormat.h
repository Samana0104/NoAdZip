#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Packages (nsp) and cards (xci) of the Nintendo Switch. Only the package is opened. The files in it stay encrypted.
class NSwitchFormat final : public NArchiveFormat
{
public:
    static constexpr quint64 CARD_LIST = 0x130; // where a card says where its files are

    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
