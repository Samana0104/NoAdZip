#include "NSectorCipher.h"

#include <QtEndian>

namespace NoAdZip
{

namespace
{

using NBlock = NBlockCipher::NBlock;

void XorBlock(NBlock& block, const NBlock& other)
{
    for(size_t index = 0; index < block.size(); index++)
    {
        block[index] ^= other[index];
    }
}

// Multiplies by x in the field of 128 bits.
[[nodiscard]] NBlock Double(const NBlock& block)
{
    constexpr quint64 POLYNOMIAL = 0x87;
    const quint64 low = qFromLittleEndian<quint64>(block.data());
    const quint64 high = qFromLittleEndian<quint64>(block.data() + sizeof(quint64));
    NBlock result;
    qToLittleEndian<quint64>((low << 1) ^ ((high >> 63) != 0 ? POLYNOMIAL : 0), result.data());
    qToLittleEndian<quint64>(high << 1 | low >> 63, result.data() + sizeof(quint64));
    return result;
}

}

NSectorCipher::NSectorCipher(const QByteArray& key, const QByteArray& numberKey)
    : aes(key)
    , numberAes(numberKey)
{
}

void NSectorCipher::Decrypt(quint8* data, size_t size, quint64 firstSector) const
{
    for(size_t pos = 0; pos < size; pos += SECTOR_SIZE)
    {
        std::array<NBlock, BLOCKS> masks{};
        qToLittleEndian<quint64>(firstSector + pos / SECTOR_SIZE, masks[0].data());
        this->numberAes.Encrypt(std::span(masks).first(1));
        std::array<NBlock, BLOCKS> blocks;
        std::memcpy(blocks.data(), data + pos, SECTOR_SIZE);
        for(size_t index = 0; index < BLOCKS; index++)
        {
            if(index > 0)
            {
                masks[index] = Double(masks[index - 1]);
            }
            XorBlock(blocks[index], masks[index]);
        }
        // The chain also mixes in the encrypted block before each one. Take it out again.
        const std::array<NBlock, BLOCKS> encrypted = blocks;
        NBlock previous{};
        this->aes.DecryptChain(blocks, previous);
        for(size_t index = 0; index < BLOCKS; index++)
        {
            XorBlock(blocks[index], masks[index]);
            if(index > 0)
            {
                XorBlock(blocks[index], encrypted[index - 1]);
            }
        }
        std::memcpy(data + pos, blocks.data(), SECTOR_SIZE);
    }
}

}
