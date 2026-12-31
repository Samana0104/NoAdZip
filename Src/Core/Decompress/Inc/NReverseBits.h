#pragma once

#include <QtEndian>

#include "NArchiveError.h"

namespace NoAdZip
{

// Reads bits from the end of the data to the start (Zstandard, LZFSE).
class NReverseBits final
{
public:
    static constexpr unsigned MIN_BITS = 57; // available after Fill

    // The last byte has a 1 bit that marks the end. At least 8 readable bytes must come before the data.
    NReverseBits(const quint8* data, const quint8* dataEnd)
        : start(data)
    {
        if(data >= dataEnd || dataEnd[-1] == 0)
        {
            ThrowDamaged();
        }
        this->pos = dataEnd - sizeof(quint64);
        this->used = static_cast<unsigned>(std::countl_zero(dataEnd[-1])) + 1;
        this->bits = qFromLittleEndian<quint64>(this->pos);
    }

    // The same for data without a mark. unused: how many bits at the top of the last byte do not count
    NReverseBits(const quint8* data, const quint8* dataEnd, unsigned unused)
        : start(data)
        , pos(dataEnd - sizeof(quint64))
        , bits(qFromLittleEndian<quint64>(this->pos))
        , used(unused)
    {
    }

    [[gnu::always_inline]] inline void Fill()
    {
        this->pos -= this->used >> 3;
        this->used &= 7;
        if(this->pos + sizeof(quint64) < this->start) [[unlikely]]
        {
            ThrowDamaged();
        }
        this->bits = qFromLittleEndian<quint64>(this->pos);
    }

    // size may be 0.
    [[gnu::always_inline]] [[nodiscard]] inline size_t Take(unsigned size)
    {
        const size_t value = ((this->bits << (this->used & 63)) >> 1) >> (63 - size);
        this->used += size;
        return value;
    }

    // size must not be 0.
    [[gnu::always_inline]] [[nodiscard]] inline size_t Peek(unsigned size) const
    {
        return (this->bits << (this->used & 63)) >> (64 - size);
    }

    [[gnu::always_inline]] inline void Drop(unsigned size)
    {
        this->used += size;
    }

    // Bits left, negative if too many were read
    [[nodiscard]] ptrdiff_t GetLeft() const
    {
        return (this->pos + sizeof(quint64) - this->start) * 8 - static_cast<ptrdiff_t>(this->used);
    }

private:
    const quint8* start;
    const quint8* pos;
    quint64 bits = 0;
    unsigned used = 0; // bits of bits that were already read, from the top
};

}
