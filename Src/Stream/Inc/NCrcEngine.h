#pragma once

#include <QtEndian>

#include "NCrcFolder.h"

namespace NoAdZip
{

// A reflected CRC with 32 bits. The polynomial decides which one.
template <quint32 POLYNOMIAL>
class NCrcEngine final
{
public:
    NCrcEngine() = delete;

    [[nodiscard]] static quint32 Update(quint32 crc, const quint8* data, size_t size)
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

private:
    static constexpr size_t SLICE_COUNT = 16; // bytes handled in one step
    static constexpr size_t BYTE_VALUES = 256;

    using NCrcTables = std::array<std::array<quint32, BYTE_VALUES>, SLICE_COUNT>;

    [[nodiscard]] static constexpr NCrcTables MakeTables()
    {
        NCrcTables tables{};
        for(quint32 value = 0; value < BYTE_VALUES; value++)
        {
            quint32 crc = value;
            for(int bit = 0; bit < 8; bit++)
            {
                crc = (crc >> 1) ^ ((crc & 1) ? POLYNOMIAL : 0);
            }
            tables[0][value] = crc;
        }
        // tables[n] is the effect of a byte that is followed by n more bytes.
        for(size_t slice = 1; slice < SLICE_COUNT; slice++)
        {
            for(size_t value = 0; value < BYTE_VALUES; value++)
            {
                const quint32 previous = tables[slice - 1][value];
                tables[slice][value] = (previous >> 8) ^ tables[0][previous & 0xFF];
            }
        }
        return tables;
    }

    // Looks up 4 bytes. lastSlice is the number of bytes in the step that follow them.
    [[nodiscard]] static inline quint32 LookUp(quint32 word, size_t lastSlice)
    {
        return TABLES[lastSlice + 3][word & 0xFF] ^ TABLES[lastSlice + 2][(word >> 8) & 0xFF] ^ TABLES[lastSlice + 1][(word >> 16) & 0xFF] ^ TABLES[lastSlice][word >> 24];
    }

    // Without the inversions at the start and at the end
    [[nodiscard]] static quint32 UpdateByTables(quint32 crc, const quint8* data, size_t size)
    {
        while(size >= SLICE_COUNT)
        {
            crc = LookUp(crc ^ qFromLittleEndian<quint32>(data), 12) ^ LookUp(qFromLittleEndian<quint32>(data + 4), 8) ^ LookUp(qFromLittleEndian<quint32>(data + 8), 4) ^ LookUp(qFromLittleEndian<quint32>(data + 12), 0);
            data += SLICE_COUNT;
            size -= SLICE_COUNT;
        }
        for(size_t index = 0; index < size; index++)
        {
            crc = (crc >> 8) ^ TABLES[0][(crc ^ data[index]) & 0xFF];
        }
        return crc;
    }

    static const NCrcTables TABLES;
    static const NCrcFolder::NFactors FACTORS;
};

template <quint32 POLYNOMIAL>
inline constexpr typename NCrcEngine<POLYNOMIAL>::NCrcTables NCrcEngine<POLYNOMIAL>::TABLES = NCrcEngine<POLYNOMIAL>::MakeTables();
template <quint32 POLYNOMIAL>
inline constexpr NCrcFolder::NFactors NCrcEngine<POLYNOMIAL>::FACTORS = NCrcFolder::MakeFactors(POLYNOMIAL, 32);

}
