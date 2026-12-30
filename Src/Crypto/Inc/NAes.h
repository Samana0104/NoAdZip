#pragma once

#include <QByteArray>

#include "NBlockCipher.h"

namespace NoAdZip
{

// AES with keys of 128, 192, or 256 bits. Uses the instructions of the processor if it has them.
class NAes final : public NBlockCipher
{
public:
    explicit NAes(const QByteArray& key);

    void Encrypt(std::span<NBlock> blocks) const override;
    // Encrypts a chain of blocks (CBC). previous is the encrypted block before them, and gets the last one of these.
    void EncryptChain(std::span<NBlock> blocks, NBlock& previous) const;
    // Decrypts a chain of blocks (CBC). previous works in the same way.
    void DecryptChain(std::span<NBlock> blocks, NBlock& previous) const;

private:
    static constexpr size_t MAX_ROUNDS = 14;

    void EncryptPlain(NBlock& block) const;
    void DecryptPlain(NBlock& block) const;

    size_t rounds;
    std::array<NBlock, MAX_ROUNDS + 1> encryptKeys{};
    std::array<NBlock, MAX_ROUNDS + 1> decryptKeys{};
};

}
