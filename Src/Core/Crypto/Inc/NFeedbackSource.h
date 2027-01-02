#pragma once

#include "NAes.h"
#include "NByteSource.h"

namespace NoAdZip
{

// Decrypts data in which each block is mixed with the encrypted block before it (CFB with AES).
class NFeedbackSource final : public NByteSource
{
public:
    NFeedbackSource(NSourcePtr source, const QByteArray& key, const QByteArray& startBlock);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    static constexpr size_t BLOCKS_AT_ONCE = 1024;
    static constexpr size_t BUFFER_SIZE = BLOCKS_AT_ONCE * NBlockCipher::BLOCK_SIZE;

    void Refill();

    NSourcePtr source;
    NAes aes;
    NBlockCipher::NBlock previous{};
    std::vector<quint8> data = std::vector<quint8>(BUFFER_SIZE);
    std::vector<NBlockCipher::NBlock> masks = std::vector<NBlockCipher::NBlock>(BLOCKS_AT_ONCE);
    size_t position = 0;
    size_t available = 0;
};

}
