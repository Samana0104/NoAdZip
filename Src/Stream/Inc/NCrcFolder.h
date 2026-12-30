#pragma once

#include <QtTypes>

namespace NoAdZip
{

// Shortens data for a CRC with the carry-less multiplication of the processor, 64 bytes in each step.
// This is many times faster than tables.
class NCrcFolder final
{
public:
    static constexpr size_t RESULT_SIZE = 16;
    static constexpr size_t MIN_SIZE = 256; // below this, tables are as fast

    // The factors that move data by 64 and by 16 bytes. They depend on the polynomial.
    struct NFactors
    {
        std::array<quint64, 2> far;
        std::array<quint64, 2> near;
    };
    // polynomial: reflected, with width bits
    [[nodiscard]] static constexpr NFactors MakeFactors(quint64 polynomial, unsigned width)
    {
        const quint64 shifted = polynomial << (64 - width);
        return { { GetPower(575, shifted), GetPower(511, shifted) }, { GetPower(191, shifted), GetPower(127, shifted) } };
    }

    [[nodiscard]] static bool IsSupported();
    // Uses up at least MIN_SIZE bytes of data, except for the last few bytes. The CRC of the result, started with 0,
    // is the CRC of all used bytes. crc: without the final inversion
    [[nodiscard]] static std::array<quint8, RESULT_SIZE> Fold(quint64 crc, const quint8*& data, size_t& size, const NFactors& factors);

    NCrcFolder() = delete;

private:
    // x to the power of exponent, modulo the polynomial. The highest bit stands for x to the power of 0.
    [[nodiscard]] static constexpr quint64 GetPower(unsigned exponent, quint64 polynomial)
    {
        // The bits below the width of the polynomial are always 0.
        quint64 value = quint64{ 1 } << 63;
        const quint64 lowestBit = polynomial & (0 - polynomial);
        const bool isWide = lowestBit < (quint64{ 1 } << 32);
        for(unsigned step = 0; step < exponent; step++)
        {
            const bool hasCarry = (value & (isWide ? quint64{ 1 } : quint64{ 1 } << 32)) != 0;
            value = (value >> 1) & (isWide ? ~quint64{ 0 } : ~quint64{ 0 } << 32);
            value ^= hasCarry ? polynomial : 0;
        }
        return value;
    }
};

}
