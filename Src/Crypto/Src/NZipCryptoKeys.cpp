#include "NZipCryptoKeys.h"

namespace NoAdZip
{

namespace
{

constexpr std::array<quint32, 256> CRC_TABLE = []
{
    std::array<quint32, 256> table{};
    for(quint32 value = 0; value < table.size(); value++)
    {
        quint32 crc = value;
        for(int bit = 0; bit < 8; bit++)
        {
            crc = (crc >> 1) ^ ((crc & 1) != 0 ? 0xEDB88320 : 0);
        }
        table[value] = crc;
    }
    return table;
}();

constexpr quint32 UpdateCrc(quint32 crc, quint8 value)
{
    return (crc >> 8) ^ CRC_TABLE[(crc ^ value) & 0xFF];
}

}

NZipCryptoKeys::NZipCryptoKeys(const QByteArray& password)
    : keys{ 0x12345678, 0x23456789, 0x34567890 }
{
    for(const char letter : password)
    {
        Update(static_cast<quint8>(letter));
    }
}

inline void NZipCryptoKeys::Update(quint8 plain)
{
    constexpr quint32 MULTIPLIER = 134775813;
    this->keys[0] = UpdateCrc(this->keys[0], plain);
    this->keys[1] = (this->keys[1] + (this->keys[0] & 0xFF)) * MULTIPLIER + 1;
    this->keys[2] = UpdateCrc(this->keys[2], static_cast<quint8>(this->keys[1] >> 24));
}

inline quint8 NZipCryptoKeys::GetMask() const
{
    const quint32 mixed = (this->keys[2] | 2) & 0xFFFF;
    return static_cast<quint8>((mixed * (mixed ^ 1)) >> 8);
}

void NZipCryptoKeys::Decrypt(quint8* data, size_t size)
{
    for(size_t index = 0; index < size; index++)
    {
        data[index] ^= GetMask();
        Update(data[index]);
    }
}

void NZipCryptoKeys::Encrypt(quint8* data, size_t size)
{
    for(size_t index = 0; index < size; index++)
    {
        const quint8 plain = data[index];
        data[index] ^= GetMask();
        Update(plain);
    }
}

}
