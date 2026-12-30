#pragma once

#include "NArchiveError.h"
#include "NInputBuffer.h"

namespace NoAdZip
{

// The original range decoder of PPMd by Dmitry Subbotin, used by RAR 3 and zip
class NPpmdCarrylessRange final
{
public:
    explicit NPpmdCarrylessRange(NInputBuffer& input)
        : input(input)
    {
    }

    void Start()
    {
        this->low = 0;
        this->range = 0xFFFFFFFF;
        this->code = this->input.ReadBe32();
    }

    [[nodiscard]] inline quint32 GetThreshold(quint32 total)
    {
        this->range /= total;
        if(this->range == 0) [[unlikely]]
        {
            ThrowDamaged();
        }
        return this->code / this->range;
    }

    inline void Decode(quint32 start, quint32 size)
    {
        start *= this->range;
        this->low += start;
        this->code -= start; // relative to low
        this->range *= size;
        while(true)
        {
            if((this->low ^ (this->low + this->range)) >= TOP_VALUE)
            {
                if(this->range >= BOTTOM_VALUE)
                {
                    break;
                }
                this->range = (0 - this->low) & (BOTTOM_VALUE - 1);
            }
            this->input.Fill();
            this->code = (this->code << 8) | *this->input.pos++;
            this->range <<= 8;
            this->low <<= 8;
        }
    }

    // prob is the probability of 0, out of 2^totalBits.
    [[nodiscard]] inline bool DecodeBit(quint32 prob, unsigned totalBits)
    {
        const quint32 total = 1U << totalBits;
        const bool bit = GetThreshold(total) >= prob;
        if(bit)
        {
            Decode(prob, total - prob);
        }
        else
        {
            Decode(0, prob);
        }
        return bit;
    }

private:
    static constexpr quint32 TOP_VALUE = 1U << 24;
    static constexpr quint32 BOTTOM_VALUE = 1U << 15;

    NInputBuffer& input;
    quint32 low = 0;
    quint32 range = 0;
    quint32 code = 0;
};

}
