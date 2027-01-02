#pragma once

#include "NLzmaModel.h"

namespace NoAdZip
{

// The adaptive binary range encoder of LZMA
class NRangeEncoder final
{
public:
    using NProb = NLzmaModel::NProb;

    void Reset()
    {
        this->low = 0;
        this->range = 0xFFFFFFFF;
        this->cachedByte = 0;
        this->cachedCount = 1;
        this->bytes.clear();
    }

    [[gnu::always_inline]] inline void EncodeBit(NProb& prob, quint32 bit)
    {
        // Without a decision, because the processor can not guess the bits
        constexpr int ZERO_TARGET = 1 << NLzmaModel::PROB_BITS;
        constexpr int ONE_TARGET = (1 << NLzmaModel::MOVE_BITS) - 1; // rounds like prob - (prob >> MOVE_BITS)
        const int oldProb = prob;
        const quint32 mask = 0 - bit;
        const quint32 bound = (this->range >> NLzmaModel::PROB_BITS) * static_cast<quint32>(oldProb);
        const int target = ZERO_TARGET + (static_cast<int>(mask) & (ONE_TARGET - ZERO_TARGET));
        prob = static_cast<NProb>(oldProb + ((target - oldProb) >> NLzmaModel::MOVE_BITS));
        this->low += bound & mask;
        this->range = bound + (mask & (this->range - 2 * bound));
        Normalize();
    }

    // The highest bit comes first.
    template <unsigned BIT_COUNT>
    inline void EncodeTree(NProb* probs, quint32 value)
    {
        quint32 node = 1;
        for(unsigned bit = BIT_COUNT; bit-- > 0;)
        {
            const quint32 next = (value >> bit) & 1;
            EncodeBit(probs[node], next);
            node = node * 2 + next;
        }
    }

    inline void EncodeReverseTree(NProb* probs, unsigned bitCount, quint32 value)
    {
        quint32 node = 1;
        for(unsigned bit = 0; bit < bitCount; bit++)
        {
            const quint32 next = (value >> bit) & 1;
            EncodeBit(probs[node], next);
            node = node * 2 + next;
        }
    }

    inline void EncodeDirectBits(quint32 value, unsigned bitCount)
    {
        while(bitCount-- > 0)
        {
            this->range >>= 1;
            this->low += this->range & (0 - ((value >> bitCount) & 1));
            Normalize();
        }
    }

    // Writes everything that is still held back.
    void Finish()
    {
        constexpr int HELD_BYTES = 5;
        for(int count = 0; count < HELD_BYTES; count++)
        {
            ShiftLow();
        }
    }

    // The size if it was finished now
    [[nodiscard]] size_t GetSize() const
    {
        return this->bytes.size() + this->cachedCount + 4;
    }

    [[nodiscard]] const std::vector<quint8>& GetBytes() const
    {
        return this->bytes;
    }

private:
    static constexpr quint32 TOP_VALUE = 1U << 24;

    [[gnu::always_inline]] inline void Normalize()
    {
        while(this->range < TOP_VALUE)
        {
            this->range <<= 8;
            ShiftLow();
        }
    }

    // A later carry can still change the last byte, and all 0xFF bytes after it, so they are held back.
    void ShiftLow()
    {
        if(this->low < 0xFF000000 || this->low > 0xFFFFFFFF)
        {
            const quint8 carry = static_cast<quint8>(this->low >> 32);
            this->bytes.push_back(static_cast<quint8>(this->cachedByte + carry));
            for(; this->cachedCount > 1; this->cachedCount--)
            {
                this->bytes.push_back(static_cast<quint8>(0xFF + carry));
            }
            this->cachedCount = 0;
            this->cachedByte = static_cast<quint8>(this->low >> 24);
        }
        this->cachedCount++;
        this->low = (this->low & 0x00FFFFFF) << 8;
    }

    quint64 low = 0;
    quint32 range = 0xFFFFFFFF;
    quint8 cachedByte = 0;
    size_t cachedCount = 1;
    std::vector<quint8> bytes;
};

}
