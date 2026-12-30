#include "NChecksum.h"

namespace NoAdZip
{

namespace
{

constexpr quint16 CRC16_POLYNOMIAL = 0xA001;

constexpr auto CRC16_TABLE = []
{
    std::array<quint16, 256> table{};
    for(size_t value = 0; value < table.size(); value++)
    {
        quint32 crc = static_cast<quint32>(value);
        for(int bit = 0; bit < 8; bit++)
        {
            crc = (crc >> 1) ^ ((crc & 1) != 0 ? CRC16_POLYNOMIAL : 0);
        }
        table[value] = static_cast<quint16>(crc);
    }
    return table;
}();

}

NCrc16Checksum::NCrc16Checksum(quint16 expected)
    : expected(expected)
{
}

quint16 NCrc16Checksum::Calculate(quint16 crc, const quint8* data, size_t size)
{
    for(size_t index = 0; index < size; index++)
    {
        crc = static_cast<quint16>((crc >> 8) ^ CRC16_TABLE[(crc ^ data[index]) & 0xFF]);
    }
    return crc;
}

void NCrc16Checksum::Update(const quint8* data, size_t size)
{
    this->crc = Calculate(this->crc, data, size);
}

bool NCrc16Checksum::IsMatch() const
{
    return this->crc == this->expected;
}

NHashChecksum::NHashChecksum(QCryptographicHash::Algorithm algorithm, QByteArray expected)
    : hash(algorithm)
    , expected(std::move(expected))
{
}

void NHashChecksum::Update(const quint8* data, size_t size)
{
    this->hash.addData(QByteArrayView(data, static_cast<qsizetype>(size)));
}

bool NHashChecksum::IsMatch() const
{
    return this->hash.resultView() == this->expected;
}

}
