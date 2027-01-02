#pragma once

#include <QByteArray>

namespace NoAdZip
{

// RIPEMD-160, which Qt does not have. Old encrypted disks use it.
class NRipemd160 final
{
public:
    static constexpr size_t HASH_SIZE = 20;

    NRipemd160() = delete;

    // PBKDF2 with HMAC
    [[nodiscard]] static QByteArray MakeKey(const QByteArray& password, const QByteArray& salt, int rounds, qsizetype size);
    [[nodiscard]] static QByteArray Hash(const QByteArray& data);
};

}
