#include "NFeedbackSource.h"

namespace NoAdZip
{

NFeedbackSource::NFeedbackSource(NSourcePtr source, const QByteArray& key, const QByteArray& startBlock)
    : source(std::move(source))
    , aes(key)
{
    std::memcpy(this->previous.data(), startBlock.constData(), std::min(this->previous.size(), static_cast<size_t>(startBlock.size())));
}

void NFeedbackSource::Refill()
{
    this->position = 0;
    this->available = this->source->ReadFully(this->data.data(), this->data.size());
    const size_t blockCount = (this->available + NBlockCipher::BLOCK_SIZE - 1) / NBlockCipher::BLOCK_SIZE;
    if(blockCount == 0)
    {
        return;
    }
    this->masks.front() = this->previous;
    std::memcpy(this->masks.data() + 1, this->data.data(), (blockCount - 1) * NBlockCipher::BLOCK_SIZE);
    std::memcpy(this->previous.data(), this->data.data() + (blockCount - 1) * NBlockCipher::BLOCK_SIZE, NBlockCipher::BLOCK_SIZE);
    this->aes.Encrypt(std::span(this->masks).first(blockCount));
    const quint8* const mask = this->masks.front().data();
    for(size_t index = 0; index < this->available; index++)
    {
        this->data[index] ^= mask[index];
    }
}

size_t NFeedbackSource::Read(quint8* out, size_t size)
{
    if(this->position == this->available)
    {
        Refill();
    }
    const size_t count = std::min(size, this->available - this->position);
    std::memcpy(out, this->data.data() + this->position, count);
    this->position += count;
    return count;
}

}
