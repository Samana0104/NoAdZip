#pragma once

#include "NAes.h"
#include "NByteSource.h"

namespace NoAdZip
{

// Decrypts data that was encrypted with AES as a chain of blocks (CBC), as in 7z and RAR.
class NChainSource final : public NByteSource
{
public:
    NChainSource(NSourcePtr source, const QByteArray& key, const QByteArray& startBlock);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    static constexpr size_t BLOCKS_AT_ONCE = 4096;

    // Reads and decrypts the next blocks. Data after the last whole block is dropped.
    void Refill();

    NSourcePtr source;
    NAes aes;
    NBlockCipher::NBlock previous{};
    std::vector<NBlockCipher::NBlock> blocks;
    size_t readPos = 0;   // in bytes
    size_t readyEnd = 0;  // decrypted up to here
    size_t loadedEnd = 0; // read from the source up to here
};

}
