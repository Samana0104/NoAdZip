#pragma once

#include <QByteArray>

#include "NSmallCipher.h"

namespace NoAdZip
{

// Triple DES with a key of 24 bytes. It is slow, so it is only for old formats.
class NTripleDes final : public NSmallCipher
{
public:
    static constexpr qsizetype KEY_SIZE = 24;

    explicit NTripleDes(const QByteArray& key);

    [[nodiscard]] quint64 Encrypt(quint64 block) const override;
    // Decrypts a chain of blocks (CBC). data: whole blocks. startBlock: at least 8 bytes
    [[nodiscard]] QByteArray DecryptChain(const QByteArray& data, const QByteArray& startBlock) const;

    // A single round without a key, in both directions. Only games use this.
    [[nodiscard]] static quint64 RunOnce(quint64 block);

private:
    using NRoundKeys = std::array<quint64, 16>;

    [[nodiscard]] static NRoundKeys MakeRoundKeys(quint64 key);
    // Decryption uses the round keys in reverse order.
    [[nodiscard]] static quint64 RunRounds(quint64 block, const NRoundKeys& keys, bool isDecrypting);

    std::array<NRoundKeys, 3> keys;
};

}
