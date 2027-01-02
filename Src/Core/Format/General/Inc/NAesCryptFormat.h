#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Files that were encrypted with AES Crypt
class NAesCryptFormat final : public NArchiveFormat
{
public:
    static constexpr QLatin1StringView MAGIC{ "AES" };
    static constexpr quint64 BLOCK_SIZE = 16;
    static constexpr quint64 KEY_SIZE = 32;
    static constexpr quint64 HASH_SIZE = 32;

    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;

    // The key from a password, as versions 1 and 2 make it
    [[nodiscard]] static QByteArray MakeKey(const QString& password, const QByteArray& startBlock);
};

}
