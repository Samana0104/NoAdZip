#include "NFseTable.h"

#include <QtEndian>

#include "NArchiveError.h"

namespace NoAdZip
{

void NFseTable::Build(unsigned newBits, std::span<const qint16> counts)
{
    this->bits = newBits;
    const size_t size = size_t{ 1 } << newBits;
    std::array<quint16, MAX_SYMBOLS> nextStates{};
    // Symbols with a probability below 1 get one state at the end.
    size_t highest = size;
    for(size_t symbol = 0; symbol < counts.size(); symbol++)
    {
        if(counts[symbol] == -1)
        {
            highest--;
            this->entries[highest].symbol = static_cast<quint8>(symbol);
            nextStates[symbol] = 1;
        }
        else
        {
            nextStates[symbol] = static_cast<quint16>(counts[symbol]);
        }
    }

    // The other symbols are spread over the table.
    const size_t step = (size >> 1) + (size >> 3) + 3;
    size_t position = 0;
    for(size_t symbol = 0; symbol < counts.size(); symbol++)
    {
        for(qint16 index = 0; index < counts[symbol]; index++)
        {
            this->entries[position].symbol = static_cast<quint8>(symbol);
            do
            {
                position = (position + step) & (size - 1);
            } while(position >= highest);
        }
    }

    for(size_t state = 0; state < size; state++)
    {
        NEntry& entry = this->entries[state];
        const quint32 next = nextStates[entry.symbol]++;
        entry.bitCount = static_cast<quint8>(newBits + 1 - static_cast<unsigned>(std::bit_width(next)));
        entry.nextBase = static_cast<quint16>((next << entry.bitCount) - size);
    }
}

const quint8* NFseTable::Read(unsigned maxBits, size_t maxSymbols, const quint8* data, const quint8* dataEnd)
{
    size_t bitPos = 0;
    const size_t bitEnd = static_cast<size_t>(dataEnd - data) * 8;
    const auto peek = [data, &bitPos, bitEnd](unsigned size) -> quint32
    {
        // The padding after the block makes this safe for one position past the end.
        if(bitPos > bitEnd)
        {
            ThrowDamaged();
        }
        return static_cast<quint32>(qFromLittleEndian<quint64>(data + bitPos / 8) >> (bitPos % 8)) & ((1U << size) - 1);
    };

    const unsigned newBits = peek(4) + 5;
    bitPos += 4;
    if(newBits > maxBits)
    {
        ThrowDamaged();
    }
    std::array<qint16, MAX_SYMBOLS> counts{};
    qint32 left = 1 << newBits;
    size_t symbol = 0;
    while(left > 0)
    {
        if(symbol >= maxSymbols)
        {
            ThrowDamaged();
        }
        // Values from 0 to left + 1. The smaller ones use one bit less.
        const unsigned valueBits = static_cast<unsigned>(std::bit_width(static_cast<quint32>(left + 1)));
        const quint32 shortCount = (1U << valueBits) - 1 - static_cast<quint32>(left + 1);
        const quint32 lowMask = (1U << (valueBits - 1)) - 1;
        quint32 value = peek(valueBits);
        if((value & lowMask) < shortCount)
        {
            value &= lowMask;
            bitPos += valueBits - 1;
        }
        else
        {
            if(value > lowMask)
            {
                value -= shortCount;
            }
            bitPos += valueBits;
        }
        const qint32 count = static_cast<qint32>(value) - 1;
        counts[symbol++] = static_cast<qint16>(count);
        left -= std::abs(count);
        if(count == 0)
        {
            quint32 zeros = 3;
            while(zeros == 3)
            {
                zeros = peek(2);
                bitPos += 2;
                symbol += zeros;
                if(symbol > maxSymbols)
                {
                    ThrowDamaged();
                }
            }
        }
    }
    if(left < 0 || bitPos > bitEnd)
    {
        ThrowDamaged();
    }
    Build(newBits, std::span<const qint16>(counts).first(symbol));
    return data + (bitPos + 7) / 8;
}

}
