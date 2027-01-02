#pragma once

#include <QByteArray>

#include "NSmallCipher.h"

namespace NoAdZip
{

// CAST5 with a key of 16 bytes (RFC 2144), which older versions of GnuPG used
class NCast5 final : public NSmallCipher
{
public:
    static constexpr qsizetype KEY_SIZE = 16;

    explicit NCast5(const QByteArray& key);

    [[nodiscard]] quint64 Encrypt(quint64 block) const override;

private:
    static constexpr size_t ROUNDS = 16;

    std::array<quint32, ROUNDS> masks{};
    std::array<int, ROUNDS> shifts{};
};

}
