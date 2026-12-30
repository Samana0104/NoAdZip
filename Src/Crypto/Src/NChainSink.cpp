#include "NChainSink.h"

namespace NoAdZip
{

namespace
{

constexpr size_t BLOCKS_AT_ONCE = 4096;

}

NChainSink::NChainSink(NByteSink& sink, const QByteArray& key, const QByteArray& startBlock)
    : sink(sink)
    , aes(key)
    , blocks(BLOCKS_AT_ONCE)
{
    std::memcpy(this->previous.data(), startBlock.constData(), std::min(this->previous.size(), static_cast<size_t>(startBlock.size())));
}

void NChainSink::Write(const quint8* data, size_t size)
{
    constexpr size_t BUFFER_SIZE = BLOCKS_AT_ONCE * NBlockCipher::BLOCK_SIZE;
    while(size > 0)
    {
        const size_t count = std::min(size, BUFFER_SIZE - this->filledSize);
        std::memcpy(this->blocks.front().data() + this->filledSize, data, count);
        this->filledSize += count;
        data += count;
        size -= count;
        if(this->filledSize == BUFFER_SIZE)
        {
            EncryptBlocks(BLOCKS_AT_ONCE);
        }
    }
}

void NChainSink::Finish()
{
    const size_t count = (this->filledSize + NBlockCipher::BLOCK_SIZE - 1) / NBlockCipher::BLOCK_SIZE;
    std::memset(this->blocks.front().data() + this->filledSize, 0, count * NBlockCipher::BLOCK_SIZE - this->filledSize);
    EncryptBlocks(count);
}

void NChainSink::EncryptBlocks(size_t count)
{
    const std::span<NBlockCipher::NBlock> ready = std::span(this->blocks).first(count);
    this->aes.EncryptChain(ready, this->previous);
    this->sink.Write(this->blocks.front().data(), count * NBlockCipher::BLOCK_SIZE);
    this->filledSize = 0;
}

}
