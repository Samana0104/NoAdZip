#include "NXpressBlock.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NHuffmanTable.h"

namespace NoAdZip
{

namespace
{

constexpr size_t SYMBOLS = 512;
constexpr size_t TABLE_SIZE = SYMBOLS / 2; // two lengths in each byte
constexpr size_t BYTE_VALUES = 256;
constexpr unsigned MAX_CODE_BITS = 15;
constexpr unsigned WORD_BITS = 16;

// Bits come in words of 16 bits. Lengths that do not fit in a code are bytes between those words, so the reader must not
// take more words than the original program did.
class NXpressReader final
{
public:
    explicit NXpressReader(std::span<const quint8> data)
        : data(data)
    {
        this->bits = ReadWord() << WORD_BITS;
        this->bits |= ReadWord();
        this->extraBits = static_cast<int>(WORD_BITS);
    }

    [[nodiscard]] inline quint32 Peek(unsigned size) const
    {
        return this->bits >> (32 - size);
    }

    inline void Drop(unsigned size)
    {
        this->bits <<= size;
        this->extraBits -= static_cast<int>(size);
        if(this->extraBits < 0)
        {
            this->bits |= ReadWord() << -this->extraBits;
            this->extraBits += static_cast<int>(WORD_BITS);
        }
    }

    [[nodiscard]] quint8 ReadU8()
    {
        if(this->pos == this->data.size())
        {
            ThrowDamaged();
        }
        return this->data[this->pos++];
    }

    [[nodiscard]] quint32 ReadWord()
    {
        quint32 word = 0;
        if(this->data.size() - this->pos >= sizeof(quint16))
        {
            word = qFromLittleEndian<quint16>(this->data.data() + this->pos);
            this->pos += sizeof(quint16);
        }
        else
        {
            // The last codes can ask for one word more than there is.
            this->missing++;
            if(this->missing > MAX_MISSING)
            {
                ThrowDamaged();
            }
        }
        return word;
    }

private:
    static constexpr int MAX_MISSING = 2;

    std::span<const quint8> data;
    size_t pos = 0;
    quint32 bits = 0;
    int extraBits = 0;
    int missing = 0;
};

}

void NXpressBlock::Unpack(std::span<const quint8> packed, std::span<quint8> out)
{
    constexpr quint32 LONG_LENGTH = 15;
    constexpr quint32 LONGER_LENGTH = 255;
    constexpr size_t MIN_MATCH = 3;
    if(packed.size() < TABLE_SIZE)
    {
        ThrowDamaged();
    }
    std::array<quint8, SYMBOLS> lengths;
    for(size_t index = 0; index < TABLE_SIZE; index++)
    {
        lengths[index * 2] = packed[index] & 0x0F;
        lengths[index * 2 + 1] = packed[index] >> 4;
    }
    NHuffmanTable<SYMBOLS, 11, MAX_CODE_BITS> table;
    table.Build(lengths.data(), lengths.size());

    NXpressReader reader(packed.subspan(TABLE_SIZE));
    size_t pos = 0;
    while(pos < out.size())
    {
        const quint32 symbol = table.Decode(reader);
        if(symbol < BYTE_VALUES)
        {
            out[pos++] = static_cast<quint8>(symbol);
            continue;
        }
        size_t length = symbol & LONG_LENGTH;
        const unsigned offsetBits = (symbol >> 4) & 15;
        if(length == LONG_LENGTH)
        {
            const quint32 more = reader.ReadU8();
            length += more;
            if(more == LONGER_LENGTH)
            {
                length = reader.ReadU8();
                length |= static_cast<size_t>(reader.ReadU8()) << 8;
            }
        }
        length += MIN_MATCH;
        size_t distance = size_t{ 1 } << offsetBits;
        if(offsetBits > 0)
        {
            distance += reader.Peek(offsetBits);
            reader.Drop(offsetBits);
        }
        if(distance > pos || length > out.size() - pos)
        {
            ThrowDamaged();
        }
        for(const size_t end = pos + length; pos < end; pos++)
        {
            out[pos] = out[pos - distance];
        }
    }
}

}
