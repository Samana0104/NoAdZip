#include "NLaylaBlock.h"

#include <QtEndian>

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

// Reads bits from the last byte to the first one, with the highest bit first.
class NBackwardBits final
{
public:
    explicit NBackwardBits(std::span<const quint8> data)
        : data(data)
        , left(data.size())
    {
    }

    [[nodiscard]] quint32 Read(unsigned count)
    {
        while(this->bitCount < count)
        {
            if(this->left == 0)
            {
                ThrowDamaged();
            }
            this->left--;
            this->bits = this->bits << 8 | this->data[this->left];
            this->bitCount += 8;
        }
        this->bitCount -= count;
        return this->bits >> this->bitCount & ((1U << count) - 1);
    }

private:
    std::span<const quint8> data;
    size_t left;
    quint32 bits = 0;
    unsigned bitCount = 0;
};

}

std::vector<quint8> NLaylaBlock::Unpack(std::span<const quint8> packed)
{
    constexpr size_t MAX_RATIO = 256; // what a length of 8 bits can give for each byte
    if(packed.size() < HEADER_SIZE + PLAIN_SIZE || std::memcmp(packed.data(), MARK.data(), MARK.size()) != 0)
    {
        ThrowDamaged();
    }
    const size_t size = qFromLittleEndian<quint32>(packed.data() + MARK.size());
    const size_t packedSize = qFromLittleEndian<quint32>(packed.data() + MARK.size() + sizeof(quint32));
    if(packedSize > packed.size() - HEADER_SIZE - PLAIN_SIZE || size / MAX_RATIO > packedSize)
    {
        ThrowDamaged();
    }
    std::vector<quint8> out(PLAIN_SIZE + size);
    std::ranges::copy(packed.subspan(HEADER_SIZE + packedSize, PLAIN_SIZE), out.begin());
    NBackwardBits bits(packed.subspan(HEADER_SIZE, packedSize));
    size_t pos = out.size(); // the last byte that was written
    while(pos > PLAIN_SIZE)
    {
        if(bits.Read(1) == 0)
        {
            out[--pos] = static_cast<quint8>(bits.Read(8));
            continue;
        }
        const size_t distance = bits.Read(DISTANCE_BITS) + MIN_MATCH;
        size_t length = MIN_MATCH;
        for(size_t level = 0;;)
        {
            const quint32 part = bits.Read(LENGTH_BITS[level]);
            length += part;
            if(part != (1U << LENGTH_BITS[level]) - 1)
            {
                break;
            }
            level = std::min(level + 1, LENGTH_BITS.size() - 1);
        }
        if(distance > out.size() - pos || length > pos - PLAIN_SIZE)
        {
            ThrowDamaged();
        }
        for(; length > 0; length--)
        {
            pos--;
            out[pos] = out[pos + distance];
        }
    }
    return out;
}

}
