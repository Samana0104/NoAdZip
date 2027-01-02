#pragma once

#include <QtEndian>

#include "NInputBuffer.h"

namespace NoAdZip
{

// Reads bits starting at the lowest bit of each byte (Deflate).
class NLsbBitReader final
{
public:
    static constexpr unsigned MIN_BITS = 56; // available after Fill

    explicit NLsbBitReader(NInputBuffer& input)
        : input(&input)
    {
    }

    // Makes at least MIN_BITS bits available. Past the end of the data they are zero.
    inline void Fill()
    {
        this->input->Fill();
        this->bits |= qFromLittleEndian<quint64>(this->input->pos) << this->count;
        this->input->pos += (63 - this->count) >> 3;
        this->count |= MIN_BITS;
    }

    // size must be at most 32, and no more than the bits left since the last Fill.
    [[nodiscard]] inline quint32 Peek(unsigned size) const
    {
        return static_cast<quint32>(this->bits & ((1ULL << size) - 1));
    }

    inline void Drop(unsigned size)
    {
        this->bits >>= size;
        this->count -= size;
    }

    [[nodiscard]] inline quint32 Take(unsigned size)
    {
        const quint32 value = Peek(size);
        Drop(size);
        return value;
    }

    [[nodiscard]] inline quint32 Read(unsigned size)
    {
        Fill();
        const quint32 value = Take(size);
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

private:
    friend class NLsbFastReader;

    NInputBuffer* input;
    quint64 bits = 0;
    unsigned count = 0;
};

}
