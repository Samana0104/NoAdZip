#pragma once

#include <QByteArray>

namespace NoAdZip
{

// Triple DES with a key of 24 bytes. Only for the few bytes of keys in old formats, because it is slow.
class NTripleDes final
{
public:
    static constexpr qsizetype KEY_SIZE = 24;
    static constexpr qsizetype BLOCK_SIZE = 8;

    explicit NTripleDes(const QByteArray& key);

    // Decrypts a chain of blocks (CBC). data: whole blocks. startBlock: at least 8 bytes
    [[nodiscard]] QByteArray DecryptChain(const QByteArray& data, const QByteArray& startBlock) const;

private:
    using NRoundKeys = std::array<quint64, 16>;

    [[nodiscard]] static NRoundKeys MakeRoundKeys(quint64 key);
    // Decryption uses the round keys in reverse order.
    [[nodiscard]] static quint64 RunRounds(quint64 block, const NRoundKeys& keys, bool isDecrypting);

    std::array<NRoundKeys, 3> keys;
};

}
