#pragma once

#include <QtEndian>

#include "NInputBuffer.h"

namespace NoAdZip
{

// Reads bits starting at the highest bit of each byte (BZip2, LZH, RAR).
class NMsbBitReader final
{
public:
    static constexpr unsigned MIN_BITS = 56; // available after Fill

    explicit NMsbBitReader(NInputBuffer& input)
        : input(&input)
    {
    }

    // Makes at least MIN_BITS bits available. Past the end of the data they are zero.
    inline void Fill()
    {
        this->input->Fill();
        this->bits |= qFromBigEndian<quint64>(this->input->pos) >> this->count;
        this->input->pos += (63 - this->count) >> 3;
        this->count |= MIN_BITS;
    }

    // The next bits, starting at bit 63
    [[nodiscard]] inline quint64 GetBits() const
    {
        return this->bits;
    }

    // size must be 1 to 32, and no more than the bits left since the last Fill.
    [[nodiscard]] inline quint32 Peek(unsigned size) const
    {
        return static_cast<quint32>(this->bits >> (64 - size));
    }

    inline void Drop(unsigned size)
    {
        this->bits <<= size;
        this->count -= size;
    }

    [[nodiscard]] inline quint32 Take(unsigned size)
    {
        const quint32 value = Peek(size);
        Drop(size);
        return value;
    }

    // size may be 0.
    [[nodiscard]] inline quint32 Read(unsigned size)
    {
        quint32 value = 0;
        if(size > 0)
        {
            Fill();
            value = Take(size);
        }
        return value;
    }

    // Throws DAMAGED if more bits were used than there are. Decoders that do not know the size of the data call this now and
    // then, because they would unpack zeros forever.
    void CheckEnd() const
    {
        const unsigned unused = this->count >> 3;
        this->input->pos -= unused;
        this->input->CheckEnd();
        this->input->pos += unused;
    }

    // Drops the rest of the current byte and gives the unused bytes back to the input. Throws DAMAGED past the end.
    void AlignToByte()
    {
        this->input->pos -= this->count >> 3;
        this->bits = 0;
        this->count = 0;
        this->input->CheckEnd();
    }

    // Number of bits used since the start of the input
    [[nodiscard]] quint64 GetBitOffset() const
    {
        const quint64 offset = this->input->GetOffset() * 8 - this->count;
        return offset;
    }

private:
    NInputBuffer* input;
    quint64 bits = 0;
    unsigned count = 0;
};

}
