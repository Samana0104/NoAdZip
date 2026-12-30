#pragma once

#include "NArchiveError.h"
#include "NInputBuffer.h"

namespace NoAdZip
{

// The range decoder that 7z uses for PPMd
class NPpmd7zRange final
{
public:
    explicit NPpmd7zRange(NInputBuffer& input)
        : input(input)
    {
    }

    void Start()
    {
        if(this->input.ReadU8() != 0)
        {
            ThrowDamaged();
        }
        this->code = this->input.ReadBe32();
        this->range = 0xFFFFFFFF;
    }

    [[nodiscard]] inline quint32 GetThreshold(quint32 total)
    {
        this->range /= total;
        return this->code / this->range;
    }

    inline void Decode(quint32 start, quint32 size)
    {
        this->code -= start * this->range;
        this->range *= size;
        Normalize();
    }

    // prob is the probability of 0, out of 2^totalBits.
    [[nodiscard]] inline bool DecodeBit(quint32 prob, unsigned totalBits)
    {
        const quint32 bound = (this->range >> totalBits) * prob;
        const bool bit = this->code >= bound;
        if(bit)
        {
            this->code -= bound;
            this->range -= bound;
        }
        else
        {
            this->range = bound;
        }
        Normalize();
        return bit;
    }

    [[nodiscard]] bool IsFinished() const
    {
        return this->code == 0;
    }

private:
    static constexpr quint32 TOP_VALUE = 1U << 24;

    inline void Normalize()
    {
        while(this->range < TOP_VALUE)
        {
            this->input.Fill();
            this->code = (this->code << 8) | *this->input.pos++;
            this->range <<= 8;
            if(this->range == 0) [[unlikely]]
            {
                ThrowDamaged();
            }
        }
    }

    NInputBuffer& input;
    quint32 range = 0;
    quint32 code = 0;
};

}
