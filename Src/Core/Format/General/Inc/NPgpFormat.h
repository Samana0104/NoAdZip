#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Files that were encrypted with a password by GnuPG, PGP, and others, and signed or packed ones without a password
class NPgpFormat final : public NArchiveFormat
{
public:
    static constexpr QByteArrayView ARMOR{ "-----BEGIN PGP MESSAGE-----" };

    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;
};

}
