#pragma once

#include <QtTypes>

namespace NoAdZip
{

// The arithmetic decoder of AZO. It works on bits, and reads zeros after the end of the data.
class NAzoRange final
{
public:
    NAzoRange(const quint8* data, size_t size)
        : pos(data)
        , end(data + size)
    {
        this->tag = TakeBits(32);
    }

    // Decodes one bit. zeroCount is how likely a 0 is, out of 2^totalBits.
    [[nodiscard]] inline bool DecodeBit(quint32 zeroCount, unsigned totalBits)
    {
        const quint32 bound = GetStep(totalBits) * zeroCount;
        const bool isOne = this->tag - this->low >= bound;
        if(isOne)
        {
            this->low += bound;
        }
        else
        {
            this->high = this->low + bound - 1;
        }
        Normalize();
        return isOne;
    }

    // Decodes a number whose values are all equally likely.
    [[nodiscard]] quint32 DecodeNumber(unsigned bitCount)
    {
        const quint32 step = GetStep(bitCount);
        const quint32 value = step == 0 ? 0 : (this->tag - this->low) / step;
        this->high = this->low + step * (value + 1) - 1;
        this->low += step * value;
        Normalize();
        return value;
    }

private:
    static constexpr quint32 TOP_BIT = 0x80000000;

    [[nodiscard]] inline quint32 GetStep(unsigned totalBits) const
    {
        const quint64 range = quint64{ this->high } - this->low + 1;
        // The full range does not fit into 32 bits. Encoders then shift a 1 by up to 32, which the processor takes modulo 32.
        const bool isFull = range > 0xFFFFFFFF;
        return isFull ? quint32{ 1 } << ((32 - totalBits) & 31) : static_cast<quint32>(range) >> totalBits;
    }

    inline void Normalize()
    {
        // Drop the highest bits that are the same in both bounds.
        const quint32 difference = this->low ^ this->high;
        if((difference & TOP_BIT) == 0)
        {
            const unsigned count = static_cast<unsigned>(std::countl_zero(difference));
            this->low = Shift(this->low, count);
            this->high = Shift(this->high, count) | GetMask(count);
            this->tag = Shift(this->tag, count) | TakeBits(count);
        }
        // Then drop the second highest bits as long as they are 1 in low and 0 in high.
        const unsigned nearCount = static_cast<unsigned>(std::min(std::countl_one(this->low << 1), std::countl_zero(this->high << 1)));
        if(nearCount > 0)
        {
            this->low = Shift(this->low, nearCount) & ~TOP_BIT;
            this->high = Shift(this->high, nearCount) | GetMask(nearCount) | TOP_BIT;
            this->tag = (Shift(this->tag, nearCount) | TakeBits(nearCount)) ^ TOP_BIT;
        }
    }

    [[nodiscard]] static constexpr quint32 Shift(quint32 value, unsigned count)
    {
        return static_cast<quint32>(quint64{ value } << count);
    }
    [[nodiscard]] static constexpr quint32 GetMask(unsigned count)
    {
        return static_cast<quint32>((quint64{ 1 } << count) - 1);
    }

    [[nodiscard]] inline quint32 TakeBits(unsigned count)
    {
        while(this->bitCount < count)
        {
            this->bits = (this->bits << 8) | (this->pos < this->end ? *this->pos : 0);
            this->pos++;
            this->bitCount += 8;
        }
        this->bitCount -= count;
        return static_cast<quint32>(this->bits >> this->bitCount) & GetMask(count);
    }

    const quint8* pos;
    const quint8* end;
    quint64 bits = 0;
    unsigned bitCount = 0;
    quint32 low = 0;
    quint32 high = 0xFFFFFFFF;
    quint32 tag = 0;
};

}
