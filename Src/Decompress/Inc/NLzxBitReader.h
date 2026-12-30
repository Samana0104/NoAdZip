#pragma once

#include <QtEndian>

#include "NArchiveError.h"
#include "NInputBuffer.h"

namespace NoAdZip
{

// Reads bits from 16 bit little-endian words, starting at the highest bit of each word (LZX).
class NLzxBitReader final
{
public:
    static constexpr unsigned WORD_BITS = 16;
    static constexpr unsigned MIN_BITS = 49; // available after Fill

    explicit NLzxBitReader(NInputBuffer& input)
        : input(&input)
    {
    }

    // Makes at least MIN_BITS bits available. Past the end of the data they are zero.
    inline void Fill()
    {
        this->input->Fill();
        while(this->count < MIN_BITS)
        {
            this->bits |= static_cast<quint64>(qFromLittleEndian<quint16>(this->input->pos)) << (64 - WORD_BITS - this->count);
            this->input->pos += sizeof(quint16);
            this->count += WORD_BITS;
        }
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
    // Throws DAMAGED if more bits were used than there are.
    void CheckEnd() const
    {
        if(this->input->pos - this->count / WORD_BITS * sizeof(quint16) > this->input->end)
        {
            ThrowDamaged();
        }
    }
    // Drops the rest of the current word. Throws DAMAGED past the end.
    void AlignToWord()
    {
        this->input->pos -= this->count / WORD_BITS * sizeof(quint16);
        this->bits = 0;
        this->count = 0;
        this->input->CheckEnd();
    }
    [[nodiscard]] bool IsAligned() const
    {
        return this->count % WORD_BITS == 0;
    }

private:
    NInputBuffer* input;
    quint64 bits = 0;
    unsigned count = 0;
};

}
