#include "NZstdHuffman.h"

#include "NArchiveError.h"
#include "NFseTable.h"
#include "NReverseBits.h"
#include "NZstdTables.h"

namespace NoAdZip
{

size_t NZstdHuffman::ReadWeights(const quint8* data, const quint8* dataEnd, std::span<quint8> weights)
{
    NFseTable table;
    data = table.Read(ZSTD_MAX_WEIGHT_TABLE_BITS, MAX_BITS + 1, data, dataEnd);
    NReverseBits bits(data, dataEnd);
    size_t firstState = bits.Take(table.bits);
    size_t secondState = bits.Take(table.bits);
    size_t count = 0;
    // The two states take turns until the bits run out.
    while(count + 2 <= weights.size())
    {
        bits.Fill();
        const NFseTable::NEntry& entry = table.entries[firstState];
        weights[count++] = entry.symbol;
        firstState = entry.nextBase + bits.Take(entry.bitCount);
        if(bits.GetLeft() < 0)
        {
            weights[count++] = table.entries[secondState].symbol;
            return count;
        }
        std::swap(firstState, secondState);
    }
    ThrowDamaged();
}

const quint8* NZstdHuffman::Read(const quint8* data, const quint8* dataEnd)
{
    if(data >= dataEnd)
    {
        ThrowDamaged();
    }
    std::array<quint8, MAX_SYMBOLS + 1> weights{};
    const size_t header = *data++;
    size_t count = 0;
    if(header < 128)
    {
        if(header > static_cast<size_t>(dataEnd - data))
        {
            ThrowDamaged();
        }
        count = ReadWeights(data, data + header, std::span(weights).first(MAX_SYMBOLS - 1));
        data += header;
    }
    else
    {
        count = header - 127;
        const size_t bytes = (count + 1) / 2;
        if(bytes > static_cast<size_t>(dataEnd - data))
        {
            ThrowDamaged();
        }
        for(size_t index = 0; index < count; index++)
        {
            weights[index] = index % 2 == 0 ? data[index / 2] >> 4 : data[index / 2] & 15;
        }
        data += bytes;
    }

    // The weight of the last symbol is not stored: it fills up the rest of the table.
    quint32 sum = 0;
    for(size_t index = 0; index < count; index++)
    {
        if(weights[index] > MAX_BITS)
        {
            ThrowDamaged();
        }
        sum += (1U << weights[index]) >> 1;
    }
    const unsigned newBits = static_cast<unsigned>(std::bit_width(sum));
    if(sum == 0 || newBits > MAX_BITS)
    {
        ThrowDamaged();
    }
    const quint32 rest = (1U << newBits) - sum;
    if(!std::has_single_bit(rest))
    {
        ThrowDamaged();
    }
    weights[count++] = static_cast<quint8>(std::bit_width(rest));

    // Symbols with a small weight have long codes and come first.
    size_t slot = 0;
    for(unsigned weight = 1; weight <= newBits; weight++)
    {
        const NEntry entry{ 0, static_cast<quint8>(newBits + 1 - weight) };
        for(size_t symbol = 0; symbol < count; symbol++)
        {
            if(weights[symbol] == weight)
            {
                const size_t repeat = size_t{ 1 } << (weight - 1);
                std::fill_n(this->table.begin() + static_cast<ptrdiff_t>(slot), repeat, NEntry{ static_cast<quint8>(symbol), entry.bitCount });
                slot += repeat;
            }
        }
    }
    this->tableBits = newBits;
    return data;
}

void NZstdHuffman::Decode(const quint8* data, const quint8* dataEnd, quint8* out, size_t size) const
{
    constexpr size_t STEP = 5; // symbols that fit in the bits of one Fill
    static_assert(STEP * MAX_BITS <= NReverseBits::MIN_BITS);
    NReverseBits bits(data, dataEnd);
    const quint8* const outEnd = out + size;
    while(out < outEnd)
    {
        bits.Fill();
        const size_t count = std::min(STEP, static_cast<size_t>(outEnd - out));
        for(size_t index = 0; index < count; index++)
        {
            const NEntry entry = this->table[bits.Peek(this->tableBits)];
            bits.Drop(entry.bitCount);
            *out++ = entry.symbol;
        }
    }
    if(bits.GetLeft() != 0)
    {
        ThrowDamaged();
    }
}

void NZstdHuffman::DecodeFour(const quint8* data, const quint8* dataEnd, quint8* out, size_t size) const
{
    constexpr size_t STREAM_COUNT = 4;
    constexpr size_t JUMP_TABLE_SIZE = 6; // sizes of the first three streams
    constexpr size_t STEP = 5;
    if(dataEnd - data < static_cast<ptrdiff_t>(JUMP_TABLE_SIZE + STREAM_COUNT) || size < JUMP_TABLE_SIZE)
    {
        ThrowDamaged();
    }
    const size_t firstSize = qFromLittleEndian<quint16>(data);
    const size_t secondSize = qFromLittleEndian<quint16>(data + 2);
    const size_t thirdSize = qFromLittleEndian<quint16>(data + 4);
    data += JUMP_TABLE_SIZE;
    if(firstSize + secondSize + thirdSize >= static_cast<size_t>(dataEnd - data))
    {
        ThrowDamaged();
    }
    const quint8* const secondData = data + firstSize;
    const quint8* const thirdData = secondData + secondSize;
    const quint8* const lastData = thirdData + thirdSize;
    const size_t segment = (size + STREAM_COUNT - 1) / STREAM_COUNT;
    if(segment * (STREAM_COUNT - 1) > size)
    {
        ThrowDamaged();
    }

    // Decode the streams side by side, so the processor can work on all of them at once.
    NReverseBits first(data, secondData);
    NReverseBits second(secondData, thirdData);
    NReverseBits third(thirdData, lastData);
    NReverseBits last(lastData, dataEnd);
    const NEntry* const entries = this->table.data();
    const unsigned peekBits = this->tableBits;
    const auto decode = [entries, peekBits](NReverseBits& bits, quint8& symbol)
    {
        const NEntry entry = entries[bits.Peek(peekBits)];
        bits.Drop(entry.bitCount);
        symbol = entry.symbol;
    };
    const size_t lastSize = size - segment * (STREAM_COUNT - 1);
    size_t index = 0;
    for(; index + STEP <= lastSize; index += STEP)
    {
        first.Fill();
        second.Fill();
        third.Fill();
        last.Fill();
        for(size_t step = 0; step < STEP; step++)
        {
            decode(first, out[index + step]);
            decode(second, out[segment + index + step]);
            decode(third, out[2 * segment + index + step]);
            decode(last, out[3 * segment + index + step]);
        }
    }
    for(; index < segment; index++)
    {
        first.Fill();
        second.Fill();
        third.Fill();
        decode(first, out[index]);
        decode(second, out[segment + index]);
        decode(third, out[2 * segment + index]);
        if(index < lastSize)
        {
            last.Fill();
            decode(last, out[3 * segment + index]);
        }
    }
    if(first.GetLeft() != 0 || second.GetLeft() != 0 || third.GetLeft() != 0 || last.GetLeft() != 0)
    {
        ThrowDamaged();
    }
}

}
