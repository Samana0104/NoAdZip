#pragma once

#include "NHuffmanTable.h"

namespace NoAdZip
{

// Reads LZMS data from its end to its start. The bits are in words of 16 bits.
class NLzmsBitReader final
{
public:
    // data: an even number of bytes
    explicit NLzmsBitReader(std::span<const quint8> data)
        : begin(data.data())
        , next(data.data() + data.size())
    {
    }

    // Makes at least 48 bits available. Behind the end of the data they are zero.
    inline void Fill()
    {
        while(this->count <= 48)
        {
            quint64 word = 0;
            if(this->next != this->begin) [[likely]]
            {
                this->next -= sizeof(quint16);
                word = qFromLittleEndian<quint16>(this->next);
            }
            this->bits |= word << (48 - this->count);
            this->count += 16;
        }
    }

    // size must be 1 to 32.
    [[nodiscard]] inline quint32 Peek(unsigned size) const
    {
        return static_cast<quint32>(this->bits >> (64 - size));
    }

    inline void Drop(unsigned size)
    {
        this->bits <<= size;
        this->count -= size;
    }

    // size may be 0.
    [[nodiscard]] inline quint32 Take(unsigned size)
    {
        quint32 value = 0;
        if(size > 0)
        {
            value = Peek(size);
            Drop(size);
        }
        return value;
    }

private:
    const quint8* begin;
    const quint8* next;
    quint64 bits = 0;
    unsigned count = 0;
};

// Builds the lengths of Huffman codes in the same way as the packer: symbols that are equally frequent are sorted by
// their number, and codes that get too long are shortened.
class NLzmsCodeLengths final
{
public:
    static constexpr unsigned MAX_LENGTH = 15;

    NLzmsCodeLengths() = delete;

    // All frequencies must be greater than 0.
    static void Build(std::span<const quint32> frequencies, std::span<quint8> lengths);
};

// A Huffman code that follows the data: it is built again after a certain number of symbols.
template <size_t MAX_SYMBOLS>
class NLzmsCode final
{
public:
    NLzmsCode(size_t symbolCount, quint32 interval)
        : symbolCount(symbolCount)
        , interval(interval)
    {
        this->frequencies.fill(1);
        Rebuild();
    }

    // Uses up to 15 bits. Call Fill on the reader first.
    [[nodiscard]] inline quint32 Decode(NLzmsBitReader& reader)
    {
        const quint32 symbol = this->table.Decode(reader);
        this->frequencies[symbol]++;
        this->leftSymbols--;
        if(this->leftSymbols == 0) [[unlikely]]
        {
            Rebuild();
            for(quint32& frequency : this->frequencies)
            {
                frequency = (frequency >> 1) + 1;
            }
        }
        return symbol;
    }

private:
    void Rebuild()
    {
        std::array<quint8, MAX_SYMBOLS> lengths{};
        NLzmsCodeLengths::Build(std::span(this->frequencies).first(this->symbolCount), std::span(lengths).first(this->symbolCount));
        this->table.Build(lengths.data(), this->symbolCount);
        this->leftSymbols = this->interval;
    }

    size_t symbolCount = 0;
    quint32 interval = 0; // how many symbols are read with the same code
    quint32 leftSymbols = 0;
    std::array<quint32, MAX_SYMBOLS> frequencies;
    NHuffmanTable<MAX_SYMBOLS, 10, NLzmsCodeLengths::MAX_LENGTH> table;
};

}
