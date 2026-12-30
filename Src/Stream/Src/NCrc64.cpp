#include "NCrc64.h"

#include <QtEndian>

#include "NCrcFolder.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 POLYNOMIAL = 0xC96C5795D7870F42;
constexpr size_t SLICE_COUNT = 8; // bytes handled in one step
constexpr size_t BYTE_VALUES = 256;

using NCrcTables = std::array<std::array<quint64, BYTE_VALUES>, SLICE_COUNT>;

constexpr NCrcTables MakeTables()
{
    NCrcTables tables{};
    for(size_t value = 0; value < BYTE_VALUES; value++)
    {
        quint64 crc = value;
        for(int bit = 0; bit < 8; bit++)
        {
            crc = (crc >> 1) ^ ((crc & 1) ? POLYNOMIAL : 0);
        }
        tables[0][value] = crc;
    }
    for(size_t slice = 1; slice < SLICE_COUNT; slice++)
    {
        for(size_t value = 0; value < BYTE_VALUES; value++)
        {
            const quint64 previous = tables[slice - 1][value];
            tables[slice][value] = (previous >> 8) ^ tables[0][previous & 0xFF];
        }
    }
    return tables;
}

constexpr NCrcTables TABLES = MakeTables();
constexpr NCrcFolder::NFactors FACTORS = NCrcFolder::MakeFactors(POLYNOMIAL, 64);

// Without the inversions at the start and at the end
quint64 UpdateByTables(quint64 crc, const quint8* data, size_t size)
{
    while(size >= SLICE_COUNT)
    {
        crc ^= qFromLittleEndian<quint64>(data);
        crc = TABLES[7][crc & 0xFF] ^ TABLES[6][(crc >> 8) & 0xFF] ^ TABLES[5][(crc >> 16) & 0xFF] ^ TABLES[4][(crc >> 24) & 0xFF] ^ TABLES[3][(crc >> 32) & 0xFF] ^ TABLES[2][(crc >> 40) & 0xFF] ^ TABLES[1][(crc >> 48) & 0xFF] ^ TABLES[0][crc >> 56];
        data += SLICE_COUNT;
        size -= SLICE_COUNT;
    }
    for(size_t index = 0; index < size; index++)
    {
        crc = (crc >> 8) ^ TABLES[0][(crc ^ data[index]) & 0xFF];
    }
    return crc;
}

}

quint64 NCrc64::Update(quint64 crc, const quint8* data, size_t size)
{
    crc = ~crc;
    if(size >= NCrcFolder::MIN_SIZE && NCrcFolder::IsSupported())
    {
        const std::array<quint8, NCrcFolder::RESULT_SIZE> folded = NCrcFolder::Fold(crc, data, size, FACTORS);
        crc = UpdateByTables(0, folded.data(), folded.size());
    }
    crc = UpdateByTables(crc, data, size);
    return ~crc;
}

}
