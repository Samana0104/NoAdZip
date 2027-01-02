#include "NOcb.h"

#include <QtEndian>

namespace NoAdZip
{

namespace
{

using NBlock = NBlockCipher::NBlock;
constexpr size_t BLOCK_SIZE = NBlockCipher::BLOCK_SIZE;

void Mix(NBlock& block, const NBlock& other)
{
    for(size_t index = 0; index < block.size(); index++)
    {
        block[index] ^= other[index];
    }
}

// Multiplies by two in the field that the mode uses.
NBlock Double(const NBlock& block)
{
    constexpr quint8 POLYNOMIAL = 0x87;
    NBlock result{};
    for(size_t index = 0; index < block.size(); index++)
    {
        const quint8 next = index + 1 < block.size() ? block[index + 1] : 0;
        result[index] = static_cast<quint8>(block[index] << 1 | next >> 7);
    }
    result.back() ^= (block.front() & 0x80) != 0 ? POLYNOMIAL : 0;
    return result;
}

}

NOcb::NOcb(const QByteArray& key)
    : aes(key)
{
    constexpr size_t MASKS = 40;
    this->lastMask = Encrypt({});
    this->signMask = Double(this->lastMask);
    this->masks.push_back(Double(this->signMask));
    while(this->masks.size() < MASKS)
    {
        this->masks.push_back(Double(this->masks.back()));
    }
}

NOcb::NBlock NOcb::Encrypt(NBlock block) const
{
    this->aes.Encrypt(std::span(&block, 1));
    return block;
}

NOcb::NBlock NOcb::HashExtra(const QByteArray& extra) const
{
    NBlock sum{};
    NBlock offset{};
    size_t number = 1;
    for(qsizetype pos = 0; pos < extra.size(); pos += BLOCK_SIZE)
    {
        const QByteArray part = extra.mid(pos, BLOCK_SIZE);
        NBlock block{};
        std::ranges::copy(part, block.begin());
        if(part.size() == static_cast<qsizetype>(BLOCK_SIZE))
        {
            Mix(offset, this->masks[static_cast<size_t>(std::countr_zero(number))]);
            number++;
        }
        else
        {
            Mix(offset, this->lastMask);
            block[static_cast<size_t>(part.size())] = 0x80;
        }
        Mix(block, offset);
        Mix(sum, Encrypt(block));
    }
    return sum;
}

std::optional<QByteArray> NOcb::Decrypt(const QByteArray& data, const QByteArray& nonce, const QByteArray& extra) const
{
    constexpr size_t BLOCKS_AT_ONCE = 256;
    constexpr quint8 BOTTOM_MASK = 0x3F;
    constexpr size_t STRETCHED = BLOCK_SIZE + sizeof(quint64);
    if(data.size() < SIGNATURE_SIZE || nonce.size() != NONCE_SIZE)
    {
        return std::nullopt;
    }
    NBlock top{};
    top[0] = 1;
    std::ranges::copy(nonce, top.begin() + 1);
    const size_t bottom = top.back() & BOTTOM_MASK;
    top.back() = static_cast<quint8>(top.back() & ~BOTTOM_MASK);
    top = Encrypt(top);
    std::array<quint8, STRETCHED + 1> stretched{};
    std::ranges::copy(top, stretched.begin());
    for(size_t index = 0; index < sizeof(quint64); index++)
    {
        stretched[BLOCK_SIZE + index] = top[index] ^ top[index + 1];
    }
    NBlock offset{};
    for(size_t index = 0; index < offset.size(); index++)
    {
        const quint32 pair = quint32{ stretched[index + bottom / 8] } << 8 | stretched[index + bottom / 8 + 1];
        offset[index] = static_cast<quint8>(pair << (bottom % 8) >> 8);
    }

    const size_t size = static_cast<size_t>(data.size() - SIGNATURE_SIZE);
    QByteArray plain(static_cast<qsizetype>(size), Qt::Uninitialized);
    NBlock sum{};
    std::vector<NBlock> blocks(BLOCKS_AT_ONCE);
    std::vector<NBlock> offsets(BLOCKS_AT_ONCE);
    std::vector<NBlock> encrypted(BLOCKS_AT_ONCE);
    size_t number = 1;
    size_t pos = 0;
    while(size - pos >= BLOCK_SIZE)
    {
        const size_t count = std::min(BLOCKS_AT_ONCE, (size - pos) / BLOCK_SIZE);
        for(size_t index = 0; index < count; index++)
        {
            Mix(offset, this->masks[static_cast<size_t>(std::countr_zero(number))]);
            number++;
            offsets[index] = offset;
            std::memcpy(blocks[index].data(), data.constData() + pos + index * BLOCK_SIZE, BLOCK_SIZE);
            Mix(blocks[index], offset);
            encrypted[index] = blocks[index];
        }
        // This is a chain of blocks, so the encrypted block before each one has to be taken out again.
        NBlock previous{};
        this->aes.DecryptChain(std::span(blocks).first(count), previous);
        for(size_t index = 0; index < count; index++)
        {
            if(index > 0)
            {
                Mix(blocks[index], encrypted[index - 1]);
            }
            Mix(blocks[index], offsets[index]);
            Mix(sum, blocks[index]);
            std::memcpy(plain.data() + pos + index * BLOCK_SIZE, blocks[index].data(), BLOCK_SIZE);
        }
        pos += count * BLOCK_SIZE;
    }
    if(pos < size)
    {
        Mix(offset, this->lastMask);
        const NBlock mask = Encrypt(offset);
        NBlock last{};
        for(size_t index = 0; index < size - pos; index++)
        {
            last[index] = static_cast<quint8>(data[static_cast<qsizetype>(pos + index)]) ^ mask[index];
            plain[static_cast<qsizetype>(pos + index)] = static_cast<char>(last[index]);
        }
        last[size - pos] = 0x80;
        Mix(sum, last);
    }
    Mix(sum, offset);
    Mix(sum, this->signMask);
    sum = Encrypt(sum);
    Mix(sum, HashExtra(extra));
    const bool isRight = QByteArrayView(sum.data(), SIGNATURE_SIZE) == QByteArrayView(data).last(SIGNATURE_SIZE);
    return isRight ? std::optional(plain) : std::nullopt;
}

}
