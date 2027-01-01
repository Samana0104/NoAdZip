#include "NOpusCoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 LAPLACE_TOTAL = 32768;

// The places of the number behind 0
[[nodiscard]] quint32 GetFirst(quint32 zero, int fall)
{
    constexpr quint32 SMALLEST = 32; // places for numbers that are not likely at all
    constexpr int MAX_FALL = 16384;
    return (LAPLACE_TOTAL - SMALLEST - zero) * static_cast<quint32>(MAX_FALL - fall) >> 15;
}

// The first place of a number. Changes the number if it is too large.
[[nodiscard]] quint32 GetLaplaceStart(int value, quint32 zero, int fall)
{
    if(value == 0)
    {
        return 0;
    }
    const int size = std::abs(value);
    quint32 start = zero;
    quint32 places = GetFirst(zero, fall);
    int number = 1;
    for(; places > 0 && number < size; number++)
    {
        places *= 2;
        start += places + 2;
        places = places * static_cast<quint32>(fall) >> 15;
    }
    const bool isNegative = value < 0;
    if(places > 0)
    {
        return start + (isNegative ? 0 : places + 1);
    }
    const int most = (static_cast<int>(LAPLACE_TOTAL - start) + (isNegative ? 1 : 0)) / 2;
    const int more = std::min(size - number, most - 1);
    return start + static_cast<quint32>(2 * more + (isNegative ? 0 : 1));
}

}

NOpusCoder::NOpusCoder(size_t size)
    : size(size)
{
}

bool NOpusCoder::CodeFlag(bool value, unsigned power)
{
    const quint32 total = 1U << power;
    const bool isSet = Find(total, value ? total - 1 : 0) == total - 1;
    Take(isSet ? total - 1 : 0, isSet ? total : total - 1, total);
    return isSet;
}

quint32 NOpusCoder::CodeNumber(quint32 value, quint32 total)
{
    constexpr unsigned MAX_BITS = 8;
    const quint32 last = total - 1;
    const unsigned bits = static_cast<unsigned>(std::bit_width(last));
    const unsigned plainBits = bits > MAX_BITS ? bits - MAX_BITS : 0;
    const quint32 places = (last >> plainBits) + 1;
    const quint32 high = Find(places, value >> plainBits);
    Take(high, high + 1, places);
    quint32 found = high;
    if(plainBits > 0)
    {
        found = high << plainBits | CodeBits(value & ((1U << plainBits) - 1), plainBits);
    }
    return std::min(found, last);
}

size_t NOpusCoder::CodeSymbol(size_t value, std::span<const quint8> table, unsigned power)
{
    const quint32 total = 1U << power;
    const quint32 place = Find(total, value == 0 ? 0 : total - table[value - 1]);
    size_t found = 0;
    while(place >= total - table[found])
    {
        found++;
    }
    Take(found == 0 ? 0 : total - table[found - 1], total - table[found], total);
    return found;
}

int NOpusCoder::CodeLaplace(int value, quint32 zero, int fall)
{
    const quint32 place = Find(LAPLACE_TOTAL, IsWriting() ? GetLaplaceStart(value, zero, fall) : 0);
    int number = 0;
    quint32 start = 0;
    quint32 places = zero;
    if(place >= zero)
    {
        number = 1;
        start = zero;
        places = GetFirst(zero, fall) + 1;
        while(places > 1 && place >= start + 2 * places)
        {
            places *= 2;
            start += places;
            places = ((places - 2) * static_cast<quint32>(fall) >> 15) + 1;
            number++;
        }
        if(places <= 1)
        {
            const quint32 more = (place - start) / 2;
            number += static_cast<int>(more);
            start += 2 * more;
        }
        if(place < start + places)
        {
            number = -number;
        }
        else
        {
            start += places;
        }
    }
    Take(start, std::min(start + places, LAPLACE_TOTAL), LAPLACE_TOTAL);
    return number;
}

int NOpusCoder::GetPosition() const
{
    return this->bitCount - std::bit_width(this->range);
}

int NOpusCoder::GetFinePosition() const
{
    static constexpr std::array<quint32, 8> EDGES{ 35733, 38967, 42495, 46340, 50535, 55109, 60097, 65535 };
    const int bits = std::bit_width(this->range);
    const quint32 top = this->range >> (bits - 16);
    quint32 part = (top >> 12) - FINE;
    part += top > EDGES[part] ? 1 : 0;
    return this->bitCount * FINE - (bits * FINE + static_cast<int>(part));
}

size_t NOpusCoder::GetSize() const
{
    return this->size;
}

quint32 NOpusCoder::GetRange() const
{
    return this->range;
}

void NOpusCoder::Skip()
{
    this->bitCount += static_cast<int>(this->size * 8) - GetPosition();
}

}
