#include "NChainSource.h"

namespace NoAdZip
{

NChainSource::NChainSource(NSourcePtr source, const QByteArray& key, const QByteArray& startBlock)
    : source(std::move(source))
    , aes(key)
    , blocks(BLOCKS_AT_ONCE)
{
    std::memcpy(this->previous.data(), startBlock.constData(), std::min(this->previous.size(), static_cast<size_t>(startBlock.size())));
}

void NChainSource::Refill()
{
    quint8* bytes = this->blocks.front().data();
    const size_t rest = this->loadedEnd - this->readyEnd;
    std::memmove(bytes, bytes + this->readyEnd, rest);
    this->loadedEnd = rest;
    this->readPos = 0;
    this->readyEnd = 0;
    const size_t capacity = this->blocks.size() * NBlockCipher::BLOCK_SIZE;
    while(this->loadedEnd < NBlockCipher::BLOCK_SIZE)
    {
        const size_t count = this->source->Read(bytes + this->loadedEnd, capacity - this->loadedEnd);
        if(count == 0)
        {
            return;
        }
        this->loadedEnd += count;
    }
    const size_t blockCount = this->loadedEnd / NBlockCipher::BLOCK_SIZE;
    this->aes.DecryptChain(std::span(this->blocks).first(blockCount), this->previous);
    this->readyEnd = blockCount * NBlockCipher::BLOCK_SIZE;
}

size_t NChainSource::Read(quint8* out, size_t size)
{
    if(this->readPos == this->readyEnd)
    {
        Refill();
    }
    const size_t count = std::min(size, this->readyEnd - this->readPos);
    std::memcpy(out, this->blocks.front().data() + this->readPos, count);
    this->readPos += count;
    return count;
}

}
