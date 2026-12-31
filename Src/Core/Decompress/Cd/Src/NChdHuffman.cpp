#include "NChdHuffman.h"

#include "NArchiveError.h"

namespace NoAdZip
{

NChdHuffman::NChdHuffman(size_t symbolCount, unsigned maxBits)
    : sizes(symbolCount)
    , maxBits(maxBits)
{
}

void NChdHuffman::ReadShortTable(NMsbBitReader& bits)
{
    constexpr quint32 REPEAT = 1;
    constexpr quint32 MIN_COUNT = 3;
    constexpr unsigned SIZE_BITS = 4;
    size_t index = 0;
    while(index < this->sizes.size())
    {
        quint32 size = bits.Read(SIZE_BITS);
        size_t count = 1;
        if(size == REPEAT)
        {
            size = bits.Read(SIZE_BITS);
            count = size == REPEAT ? 1 : bits.Read(SIZE_BITS) + MIN_COUNT;
        }
        if(count > this->sizes.size() - index)
        {
            ThrowDamaged();
        }
        std::fill_n(this->sizes.begin() + static_cast<ptrdiff_t>(index), count, static_cast<quint8>(size));
        index += count;
    }
    MakeTable();
}

void NChdHuffman::ReadLongTable(NMsbBitReader& bits)
{
    constexpr size_t SIZE_COUNT = 24;
    constexpr unsigned MAX_SIZE_BITS = 6;
    constexpr quint32 END = 7;
    constexpr quint32 MIN_COUNT = 2;
    NChdHuffman sizeCodes(SIZE_COUNT, MAX_SIZE_BITS);
    sizeCodes.sizes[0] = static_cast<quint8>(bits.Read(3));
    for(size_t index = bits.Read(3) + 1; index < SIZE_COUNT; index++)
    {
        const quint32 size = bits.Read(3);
        if(size == END)
        {
            break;
        }
        sizeCodes.sizes[index] = static_cast<quint8>(size);
    }
    sizeCodes.MakeTable();

    const unsigned countBits = static_cast<unsigned>(std::bit_width(this->sizes.size() - 9));
    quint8 last = 0;
    size_t index = 0;
    while(index < this->sizes.size())
    {
        const quint32 value = sizeCodes.Read(bits);
        size_t count = 1;
        if(value > 0)
        {
            last = static_cast<quint8>(value - 1);
        }
        else
        {
            count = bits.Read(3);
            count += MIN_COUNT + (count == END ? bits.Read(countBits) : 0);
        }
        count = std::min(count, this->sizes.size() - index);
        std::fill_n(this->sizes.begin() + static_cast<ptrdiff_t>(index), count, last);
        index += count;
    }
    MakeTable();
}

void NChdHuffman::MakeTable()
{
    this->table.assign(size_t{ 1 } << this->maxBits, {});
    size_t position = 0;
    for(unsigned size = this->maxBits; size > 0; size--)
    {
        const size_t step = size_t{ 1 } << (this->maxBits - size);
        for(size_t symbol = 0; symbol < this->sizes.size(); symbol++)
        {
            if(this->sizes[symbol] > this->maxBits)
            {
                ThrowDamaged();
            }
            if(this->sizes[symbol] != size)
            {
                continue;
            }
            if(position % step != 0 || step > this->table.size() - position)
            {
                ThrowDamaged();
            }
            std::fill_n(this->table.begin() + static_cast<ptrdiff_t>(position), step, NCode{ static_cast<quint16>(symbol), static_cast<quint8>(size) });
            position += step;
        }
    }
}

quint32 NChdHuffman::Read(NMsbBitReader& bits) const
{
    bits.Fill();
    const NCode code = this->table[bits.Peek(this->maxBits)];
    if(code.size == 0)
    {
        ThrowDamaged();
    }
    bits.Drop(code.size);
    return code.symbol;
}

std::vector<quint8> NChdHuffman::Unpack(const NInputPtr& input, size_t size)
{
    constexpr size_t BYTE_VALUES = 256;
    constexpr unsigned MAX_BITS = 16;
    NMsbBitReader bits(*input);
    NChdHuffman codes(BYTE_VALUES, MAX_BITS);
    codes.ReadLongTable(bits);
    std::vector<quint8> out(size);
    std::ranges::generate(out, [&codes, &bits]
                          {
                              return static_cast<quint8>(codes.Read(bits));
                          });
    bits.CheckEnd();
    return out;
}

}
