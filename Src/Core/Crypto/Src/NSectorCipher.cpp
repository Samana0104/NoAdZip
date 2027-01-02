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
    for(size_t pos = 0; pos + SECTOR_SIZE <= size; pos += SECTOR_SIZE)
    {
        DecryptSector({ data + pos, SECTOR_SIZE }, firstSector + pos / SECTOR_SIZE);
    }
}

void NSectorCipher::DecryptSector(std::span<quint8> sector, quint64 number) const
{
    constexpr size_t BLOCKS = 32;
    NBlock mask{};
    qToLittleEndian<quint64>(number, mask.data());
    this->numberAes.Encrypt(std::span(&mask, 1));
    NBlock last{};
    NBlock previous{};
    for(size_t pos = 0; pos < sector.size(); pos += BLOCKS * NBlockCipher::BLOCK_SIZE)
    {
        const size_t size = std::min(sector.size() - pos, BLOCKS * NBlockCipher::BLOCK_SIZE);
        const size_t count = size / NBlockCipher::BLOCK_SIZE;
        std::array<NBlock, BLOCKS> masks;
        std::array<NBlock, BLOCKS> blocks;
        std::memcpy(blocks.data(), sector.data() + pos, size);
        for(size_t index = 0; index < count; index++)
        {
            masks[index] = mask;
            XorBlock(blocks[index], mask);
            mask = Double(mask);
        }
        // The chain also mixes in the encrypted block before each one. Take it out again.
        const std::array<NBlock, BLOCKS> encrypted = blocks;
        this->aes.DecryptChain(std::span(blocks).first(count), previous);
        for(size_t index = 0; index < count; index++)
        {
            XorBlock(blocks[index], masks[index]);
            XorBlock(blocks[index], index > 0 ? encrypted[index - 1] : last);
        }
        last = encrypted[count - 1];
        std::memcpy(sector.data() + pos, blocks.data(), size);
    }
}

void NSectorCipher::EncryptSector(std::span<quint8> sector, quint64 number) const
{
    constexpr size_t BLOCKS = 32;
    NBlock mask{};
    qToLittleEndian<quint64>(number, mask.data());
    this->numberAes.Encrypt(std::span(&mask, 1));
    for(size_t pos = 0; pos < sector.size(); pos += BLOCKS * NBlockCipher::BLOCK_SIZE)
    {
        const size_t size = std::min(sector.size() - pos, BLOCKS * NBlockCipher::BLOCK_SIZE);
        const size_t count = size / NBlockCipher::BLOCK_SIZE;
        std::array<NBlock, BLOCKS> masks;
        std::array<NBlock, BLOCKS> blocks;
        std::memcpy(blocks.data(), sector.data() + pos, size);
        for(size_t index = 0; index < count; index++)
        {
            masks[index] = mask;
            XorBlock(blocks[index], mask);
            mask = Double(mask);
        }
        this->aes.Encrypt(std::span(blocks).first(count));
        for(size_t index = 0; index < count; index++)
        {
            XorBlock(blocks[index], masks[index]);
        }
        std::memcpy(sector.data() + pos, blocks.data(), size);
    }
}

}
