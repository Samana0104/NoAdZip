#include "NZipCryptoSource.h"

#include "NArchiveError.h"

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

NZipCryptoSource::NZipCryptoSource(NSourcePtr source, const QByteArray& password, const QByteArray& header, quint8 checkByte)
    : source(std::move(source))
    , keys{ 0x12345678, 0x23456789, 0x34567890 }
{
    for(const char letter : password)
    {
        UpdateKeys(static_cast<quint8>(letter));
    }
    quint8 last = 0;
    for(const char value : header)
    {
        last = Decrypt(static_cast<quint8>(value));
    }
    if(last != checkByte)
    {
        throw NArchiveError(NArchiveErrorKind::WRONG_PASSWORD);
    }
}

inline void NZipCryptoSource::UpdateKeys(quint8 plain)
{
    constexpr quint32 MULTIPLIER = 134775813;
    this->keys[0] = UpdateCrc(this->keys[0], plain);
    this->keys[1] = (this->keys[1] + (this->keys[0] & 0xFF)) * MULTIPLIER + 1;
    this->keys[2] = UpdateCrc(this->keys[2], static_cast<quint8>(this->keys[1] >> 24));
}

inline quint8 NZipCryptoSource::Decrypt(quint8 value)
{
    const quint32 mixed = (this->keys[2] | 2) & 0xFFFF;
    const quint8 plain = static_cast<quint8>(value ^ ((mixed * (mixed ^ 1)) >> 8));
    UpdateKeys(plain);
    return plain;
}

size_t NZipCryptoSource::Read(quint8* out, size_t size)
{
    const size_t count = this->source->Read(out, size);
    for(size_t index = 0; index < count; index++)
    {
        out[index] = Decrypt(out[index]);
    }
    return count;
}

}
