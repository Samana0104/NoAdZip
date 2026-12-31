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
        const quint32 oldProb = prob;
        quint32 unused = 0;
        prob = Step(oldProb, value, unused, 0);
    }

    // Returns 1 followed by the decoded bits.
    template <unsigned BIT_COUNT>
    [[gnu::always_inline]] [[nodiscard]] inline quint32 DecodeTree(NProb* probs)
    {
        // Each bit decides between two probabilities for the next bit. Both are loaded before the bit is known,
        // because waiting for memory would take longer than everything else.
        quint32 value = 1;
        quint32 prob = probs[1];
#pragma GCC unroll 8
        for(unsigned bit = 0; bit < BIT_COUNT; bit++)
        {
            const quint32 node = value;
            const bool isLast = bit + 1 == BIT_COUNT;
            quint32 nextProb = isLast ? 0 : probs[size_t{ node } * 2];
            const quint32 nextProbForOne = isLast ? 0 : probs[size_t{ node } * 2 + 1];
            probs[node] = Step(prob, value, nextProb, nextProbForOne);
            prob = nextProb;
        }
        return value;
    }

    // The same for a literal after a match. matchByte helps to predict the bits until the first one that differs.
    // Returns 1 followed by the decoded bits.
    [[gnu::always_inline]] [[nodiscard]] inline quint32 DecodeMatchedTree(NProb* probs, quint32 matchByte)
    {
        quint32 value = 1;
        quint32 offset = 0x100; // 0 after the first bit that differs
        matchByte <<= 1;
        quint32 node = offset + (matchByte & offset) + 1;
        quint32 prob = probs[node];
#pragma GCC unroll 8
        for(unsigned bit = 0; bit < 8; bit++)
        {
            const quint32 matchBit = matchByte & offset;
            matchByte <<= 1;
            const quint32 offsetForZero = offset ^ matchBit;
            const quint32 offsetForOne = matchBit;
            const quint32 nodeForZero = offsetForZero + (matchByte & offsetForZero) + value * 2;
            const quint32 nodeForOne = offsetForOne + (matchByte & offsetForOne) + value * 2 + 1;
            const bool isLast = bit == 7;
            quint32 nextProb = isLast ? 0 : probs[nodeForZero];
            const quint32 nextProbForOne = isLast ? 0 : probs[nodeForOne];
            const quint32 oldValue = value;
            probs[node] = Step(prob, value, nextProb, nextProbForOne);
            const quint32 mask = value - oldValue * 2 - 1; // all ones for a 0 bit
            offset = matchBit ^ (offset & mask);
            node = offset + (matchByte & offset) + value;
            prob = nextProb;
        }
        return value;
    }

    // The lowest bit comes first. Returns the decoded bits.
    [[gnu::always_inline]] [[nodiscard]] inline quint32 DecodeReverseTree(NProb* probs, unsigned bitCount)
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

    // The same for a fixed number of bits, which is faster.
    template <unsigned BIT_COUNT>
    [[gnu::always_inline]] [[nodiscard]] inline quint32 DecodeReverseTree(NProb* probs)
    {
        const quint32 value = DecodeTree<BIT_COUNT>(probs);
        quint32 result = 0;
#pragma GCC unroll 8
        for(unsigned bit = 0; bit < BIT_COUNT; bit++)
        {
            result |= ((value >> bit) & 1) << (BIT_COUNT - 1 - bit);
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
    static constexpr quint32 ZERO_TARGET = (1U << PROB_BITS) - ((1U << MOVE_BITS) - 1);

    // Decodes one bit with a probability, and appends it to value. Returns the new probability.
    // choice becomes choiceForOne if the bit is 1.
    [[gnu::always_inline]] [[nodiscard]] inline NProb Step(quint32 prob, quint32& value, quint32& choice, quint32 choiceForOne)
    {
        Normalize();
        const quint32 bound = (this->range >> PROB_BITS) * prob;
        // Moves toward 2048 for a 0 bit and toward 31 >> 5 = 0 for a 1 bit.
        quint32 change = prob - ZERO_TARGET;
#if defined(__x86_64__)
        // Compilers do not find this: one subtraction decides everything through the carry flag, which is set for a 0 bit.
        const quint32 oldCode = this->code;
        quint32 newCode = oldCode;
        quint32 newRange = this->range - bound;
        quint32 newValue = value * 2 + 1;
        asm("subl %[bound], %[code]\n\t"
            "cmovbl %[oldCode], %[code]\n\t"
            "cmovbl %[bound], %[range]\n\t"
            "cmovael %[prob], %[change]\n\t"
            "cmovael %[choiceForOne], %[choice]\n\t"
            "sbbl $0, %[value]"
            : [code] "+&r"(newCode), [range] "+&r"(newRange), [change] "+&r"(change), [choice] "+&r"(choice), [value] "+&r"(newValue)
            : [bound] "r"(bound), [oldCode] "r"(oldCode), [prob] "r"(prob), [choiceForOne] "r"(choiceForOne)
            : "cc");
        this->code = newCode;
        this->range = newRange;
        value = newValue;
#else
        const bool isZero = this->code < bound;
        this->range = isZero ? bound : this->range - bound;
        this->code = isZero ? this->code : this->code - bound;
        change = isZero ? change : prob;
        choice = isZero ? choice : choiceForOne;
        value = value * 2 + (isZero ? 0 : 1);
#endif
        return static_cast<NProb>(prob - static_cast<quint32>(static_cast<qint32>(change) >> MOVE_BITS));
    }

    quint32 range = 0;
    quint32 code = 0;
};

}
