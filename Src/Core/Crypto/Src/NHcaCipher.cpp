#include "NHcaCipher.h"

namespace NoAdZip
{

namespace
{

constexpr quint8 LAST = 0xFF; // The first and the last byte always stand for themselves.

// Mixes the numbers from 0 to 15.
[[nodiscard]] std::array<quint8, 16> MixNumbers(quint8 key)
{
    const unsigned factor = (key & 1U) << 3 | 5U;
    const unsigned step = (key & 0xEU) | 1U;
    std::array<quint8, 16> numbers{};
    unsigned number = key >> 4;
    for(quint8& out : numbers)
    {
        number = (number * factor + step) & 0xF;
        out = static_cast<quint8>(number);
    }
    return numbers;
}

}

NHcaCipher::NTable NHcaCipher::MakePlain()
{
    NTable table{};
    std::iota(table.begin(), table.end(), quint8{ 0 });
    return table;
}

NHcaCipher::NTable NHcaCipher::MakeFixed()
{
    constexpr unsigned FACTOR = 13;
    constexpr unsigned STEP = 11;
    NTable table{};
    quint8 value = 0;
    for(size_t index = 1; index < LAST; index++)
    {
        do
        {
            value = static_cast<quint8>(value * FACTOR + STEP);
        } while(value == 0 || value == LAST);
        table[index] = value;
    }
    table[LAST] = LAST;
    return table;
}

NHcaCipher::NTable NHcaCipher::Make(quint64 key)
{
    constexpr size_t STEP = 17;
    key -= key == 0 ? 0 : 1;
    std::array<quint8, 7> part{};
    for(size_t index = 0; index < part.size(); index++)
    {
        part[index] = static_cast<quint8>(key >> 8 * index);
    }
    const auto mix = [&part](size_t first, size_t second)
    {
        return static_cast<quint8>(part[first] ^ part[second]);
    };
    const std::array<quint8, 16> seeds{ part[1], mix(1, 6), mix(2, 3), part[2], mix(2, 1), mix(3, 4), part[3], mix(3, 2), mix(4, 5), part[4], mix(4, 3), mix(5, 6), part[5], mix(5, 4), mix(6, 1), part[6] };
    const std::array<quint8, 16> rows = MixNumbers(part[0]);
    NTable mixed{};
    for(size_t row = 0; row < rows.size(); row++)
    {
        const std::array<quint8, 16> columns = MixNumbers(seeds[row]);
        for(size_t column = 0; column < columns.size(); column++)
        {
            mixed[row * columns.size() + column] = static_cast<quint8>(rows[row] << 4 | columns[column]);
        }
    }
    NTable table{};
    size_t out = 1;
    for(size_t index = 1; index <= table.size(); index++)
    {
        const quint8 value = mixed[index * STEP % table.size()];
        if(value != 0 && value != LAST && out < LAST)
        {
            table[out++] = value;
        }
    }
    table[LAST] = LAST;
    return table;
}

quint64 NHcaCipher::MixKey(quint64 key, quint16 packKey)
{
    return packKey == 0 ? key : key * (quint64{ packKey } << 16 | static_cast<quint16>(~packKey + 2));
}

}
