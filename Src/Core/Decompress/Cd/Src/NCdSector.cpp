#include "NCdSector.h"

#include <QtEndian>

namespace NoAdZip
{

namespace
{

struct NParityTables
{
    std::array<quint8, 256> forward{};
    std::array<quint8, 256> backward{};
};

[[nodiscard]] constexpr NParityTables MakeTables()
{
    constexpr unsigned POLYNOMIAL = 0x11D;
    NParityTables tables;
    for(unsigned value = 0; value < tables.forward.size(); value++)
    {
        const unsigned next = value << 1 ^ (value & 0x80 ? POLYNOMIAL : 0);
        tables.forward[value] = static_cast<quint8>(next);
        tables.backward[value ^ (next & 0xFF)] = static_cast<quint8>(value);
    }
    return tables;
}

// How the bytes of a sector are put into rows for the error correction
struct NParityShape
{
    size_t rows = 0;
    size_t columns = 0;
    size_t rowStep = 0;
    size_t columnStep = 0;
    size_t outStart = 0;
};

// For mode 2, the four bytes of the header count as zero.
void WriteParity(std::span<quint8, NCdSector::SIZE> sector, const NParityShape& shape, bool isHeaderZero)
{
    static constexpr NParityTables TABLES = MakeTables();
    constexpr size_t DATA_START = NCdSector::SYNC.size();
    constexpr size_t HEADER_SIZE = 4;
    const size_t size = shape.rows * shape.columns;
    for(size_t row = 0; row < shape.rows; row++)
    {
        size_t position = (row >> 1) * shape.rowStep + (row & 1);
        quint8 first = 0;
        quint8 second = 0;
        for(size_t column = 0; column < shape.columns; column++)
        {
            const quint8 value = isHeaderZero && position < HEADER_SIZE ? 0 : sector[DATA_START + position];
            position += shape.columnStep;
            position -= position >= size ? size : 0;
            first = TABLES.forward[first ^ value];
            second ^= value;
        }
        first = TABLES.backward[TABLES.forward[first] ^ second];
        sector[shape.outStart + row] = first;
        sector[shape.outStart + shape.rows + row] = first ^ second;
    }
}

[[nodiscard]] constexpr std::array<quint32, 256> MakeChecksumTable()
{
    constexpr quint32 POLYNOMIAL = 0xD8018001;
    std::array<quint32, 256> table{};
    for(quint32 value = 0; value < table.size(); value++)
    {
        quint32 sum = value;
        for(int bit = 0; bit < 8; bit++)
        {
            sum = sum >> 1 ^ ((sum & 1) != 0 ? POLYNOMIAL : 0);
        }
        table[value] = sum;
    }
    return table;
}

[[nodiscard]] quint32 GetChecksum(std::span<const quint8> data)
{
    static constexpr std::array<quint32, 256> TABLE = MakeChecksumTable();
    quint32 sum = 0;
    for(const quint8 value : data)
    {
        sum = sum >> 8 ^ TABLE[(sum ^ value) & 0xFF];
    }
    return sum;
}

}

void NCdSector::Restore(std::span<quint8, SIZE> sector)
{
    constexpr NParityShape ROWS{ 86, 24, 2, 86, 0x81C };
    constexpr NParityShape DIAGONALS{ 52, 43, 86, 88, 0x8C8 };
    std::ranges::copy(SYNC, sector.begin());
    const bool isHeaderZero = sector[MODE_START] == 2;
    WriteParity(sector, ROWS, isHeaderZero);
    WriteParity(sector, DIAGONALS, isHeaderZero);
}

void NCdSector::Make(std::span<quint8, SIZE> sector, quint64 frame)
{
    constexpr quint64 FRAMES_IN_SECOND = 75;
    constexpr quint64 SECONDS_IN_MINUTE = 60;
    constexpr size_t SUM_START = MODE_1_DATA_START + DATA_SIZE;
    // A digit in each half
    const auto toDigits = [](quint64 value)
    {
        return static_cast<quint8>(value / 10 << 4 | value % 10);
    };
    const quint64 seconds = frame / FRAMES_IN_SECOND;
    std::ranges::copy(SYNC, sector.begin());
    sector[SYNC.size()] = toDigits(seconds / SECONDS_IN_MINUTE);
    sector[SYNC.size() + 1] = toDigits(seconds % SECONDS_IN_MINUTE);
    sector[SYNC.size() + 2] = toDigits(frame % FRAMES_IN_SECOND);
    sector[MODE_START] = 1;
    std::ranges::fill(sector.subspan(SUM_START), quint8{ 0 });
    qToLittleEndian(GetChecksum(sector.first(SUM_START)), sector.data() + SUM_START);
    Restore(sector);
}

size_t NCdSector::GetDataStart(std::span<const quint8, SIZE> sector)
{
    constexpr size_t MODE_2_START = 24;
    return sector[MODE_START] == 2 ? MODE_2_START : MODE_1_DATA_START;
}

}
