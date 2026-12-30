#pragma once

#include "NHuffmanTable.h"
#include "NMsbBitReader.h"

namespace NoAdZip
{

// A Huffman code as LHA and the formats based on it store it
template <size_t SYMBOLS, unsigned FAST_BITS>
class NLzhCode final
{
public:
    [[nodiscard]] inline quint32 Decode(NMsbBitReader& reader) const
    {
        return this->single ? *this->single : this->codes.Decode(reader);
    }

    // A code with a single symbol that takes no bits
    void SetSingle(quint32 symbol)
    {
        this->single = symbol;
    }

    void Build(const std::array<quint8, SYMBOLS>& lengths)
    {
        this->single.reset();
        this->codes.Build(lengths.data(), lengths.size());
    }

    // Reads the lengths themselves, which works for codes with few symbols.
    // gapPos: after this many lengths, up to three symbols can be left out.
    void Read(NMsbBitReader& reader, size_t maxCount, unsigned countBits, std::optional<size_t> gapPos)
    {
        const size_t count = reader.Read(countBits);
        if(count == 0)
        {
            SetSingle(reader.Read(countBits));
            return;
        }
        if(count > maxCount || maxCount > SYMBOLS)
        {
            ThrowDamaged();
        }
        std::array<quint8, SYMBOLS + 3> lengths{};
        size_t index = 0;
        while(index < count)
        {
            // Three bits. From 7 on, each further 1 bit adds one.
            constexpr quint32 LONG_LENGTH = 7;
            quint32 length = reader.Read(3);
            if(length == LONG_LENGTH)
            {
                while(reader.Read(1) != 0)
                {
                    length++;
                    if(length > MAX_CODE_BITS)
                    {
                        ThrowDamaged();
                    }
                }
            }
            lengths[index++] = static_cast<quint8>(length);
            if(index == gapPos)
            {
                index += reader.Read(2);
            }
        }
        this->single.reset();
        this->codes.Build(lengths.data(), SYMBOLS);
    }

private:
    static constexpr quint32 MAX_CODE_BITS = 16;
    static constexpr unsigned MAX_TABLE_BITS = 32;

    NHuffmanTable<SYMBOLS, FAST_BITS, MAX_TABLE_BITS> codes;
    std::optional<quint32> single;
};

}
