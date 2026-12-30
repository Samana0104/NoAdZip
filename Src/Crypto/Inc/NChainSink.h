#pragma once

#include "NAes.h"
#include "NByteSink.h"

namespace NoAdZip
{

// Encrypts data with AES as a chain of blocks (CBC). NChainSource reads this.
class NChainSink final : public NByteSink
{
public:
    NChainSink(NByteSink& sink, const QByteArray& key, const QByteArray& startBlock);

    using NByteSink::Write;
    void Write(const quint8* data, size_t size) override;
    // Fills the last block with zeros.
    void Finish();

private:
    void EncryptBlocks(size_t count);

    NByteSink& sink;
    NAes aes;
    NBlockCipher::NBlock previous{};
    std::vector<NBlockCipher::NBlock> blocks;
    size_t filledSize = 0; // bytes in the blocks that are not encrypted yet
};

}
