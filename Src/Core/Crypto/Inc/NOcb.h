#pragma once

#include "NAes.h"

namespace NoAdZip
{

// Encrypts and signs at once (AES in OCB mode, RFC 7253). Newer versions of GnuPG use it.
class NOcb final
{
public:
    static constexpr qsizetype NONCE_SIZE = 15;
    static constexpr qsizetype SIGNATURE_SIZE = 16;

    explicit NOcb(const QByteArray& key);

    // data: with the signature at its end. extra: signed, but not encrypted
    // Returns nothing if the signature is wrong.
    [[nodiscard]] std::optional<QByteArray> Decrypt(const QByteArray& data, const QByteArray& nonce, const QByteArray& extra) const;

private:
    using NBlock = NBlockCipher::NBlock;

    [[nodiscard]] NBlock Encrypt(NBlock block) const;
    [[nodiscard]] NBlock HashExtra(const QByteArray& extra) const;

    NAes aes;
    NBlock lastMask{};         // for the last block if it is not whole
    NBlock signMask{};         // for the signature
    std::vector<NBlock> masks; // for the others, by how often their number can be halved
};

}
