#pragma once

#include <QtEndian>

#include "NArchiveError.h"
#include "NInputBuffer.h"

namespace NoAdZip
{

// The adaptive binary range decoder of LZMA
class NRangeDecoder final
{
public:
    using NProb = quint16;
    static constexpr unsigned PROB_BITS = 11;
    static constexpr NProb PROB_START = 1U << (PROB_BITS - 1);
    static constexpr size_t HEADER_SIZE = 5;

    // Reads the first bytes. They must already be buffered.
    void Start(const quint8* data)
    {
        if(data[0] != 0)
        {
            ThrowDamaged();
        }
        this->range = 0xFFFFFFFF;
        this->code = qFromBigEndian<quint32>(data + 1);
        this->pos = data + HEADER_SIZE;
    }

    // True when the encoder flushed cleanly at this point.
    [[nodiscard]] bool IsFinished() const
    {
        return this->code == 0;
    }

    [[gnu::always_inline]] inline void Normalize()
    {
        if(this->range < TOP_VALUE)
        {
            this->range <<= 8;
            this->code = (this->code << 8) | *this->pos++;
        }
    }

    [[gnu::always_inline]] [[nodiscard]] inline bool DecodeBit(NProb& prob)
    {
        Normalize();
        const quint32 bound = (this->range >> PROB_BITS) * prob;
        const bool bit = this->code >= bound;
        if(!bit)
        {
            this->range = bound;
            prob = static_cast<NProb>(prob + (((1U << PROB_BITS) - prob) >> MOVE_BITS));
        }
        else
        {
            this->range -= bound;
            this->code -= bound;
            prob = static_cast<NProb>(prob - (prob >> MOVE_BITS));
        }
        return bit;
    }

    // Decodes one bit and appends it to value. Written without a branch, for bits that are hard to predict.
    [[gnu::always_inline]] inline void AppendBit(NProb& prob, quint32& value)
    {
        Normalize();
        const quint32 bound = (this->range >> PROB_BITS) * prob;
        const quint32 rest = this->code - bound;
        const quint32 mask = this->code < bound ? 0xFFFFFFFF : 0; // all ones for a 0 bit
        this->range = ((this->range - bound) & ~mask) + (bound & mask);
        this->code = rest + (bound & mask);
        // Moves toward 2048 for a 0 bit and toward 31 >> 5 = 0 for a 1 bit.
        const quint32 target = ((1U << PROB_BITS) - ((1U << MOVE_BITS) - 1)) & mask;
        prob = static_cast<NProb>(prob - static_cast<quint32>(static_cast<qint32>(prob - target) >> MOVE_BITS));
        value = value * 2 + 1 + mask;
    }

    // Returns 1 followed by the decoded bits.
    template <unsigned BIT_COUNT>
    [[gnu::always_inline]] [[nodiscard]] inline quint32 DecodeTree(NProb* probs)
    {
        quint32 value = 1;
        for(unsigned bit = 0; bit < BIT_COUNT; bit++)
        {
            AppendBit(probs[value], value);
        }
        return value;
    }

    [[nodiscard]] inline quint32 DecodeReverseTree(NProb* probs, unsigned bitCount)
    {
        quint32 value = 1;
        quint32 result = 0;
        for(unsigned bit = 0; bit < bitCount; bit++)
        {
            AppendBit(probs[value], value);
            result |= (value & 1) << bit;
        }
        return result;
    }

    [[nodiscard]] inline quint32 DecodeDirectBits(unsigned bitCount)
    {
        quint32 result = 0;
        while(bitCount > 0)
        {
            Normalize();
            this->range >>= 1;
            this->code -= this->range;
            const quint32 mask = 0 - (this->code >> 31); // all ones for a 0 bit
            this->code += this->range & mask;
            result = (result << 1) + mask + 1;
            bitCount--;
        }
        return result;
    }

    const quint8* pos = nullptr; // next byte of the packed data

private:
    static constexpr quint32 TOP_VALUE = 1U << 24;
    static constexpr unsigned MOVE_BITS = 5;

    quint32 range = 0;
    quint32 code = 0;
};

}
