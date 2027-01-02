#pragma once

#include "NLsbBitReader.h"

namespace NoAdZip
{

// Takes over from a bit reader for the inner loop of a decoder. It keeps the position in a local variable, so the processor does not
// wait for the memory. Call Store before the bit reader or the input is used again.
class NLsbFastReader final
{
public:
    explicit NLsbFastReader(NLsbBitReader& reader)
        : reader(reader)
        , bits(reader.bits)
        , count(reader.count)
        , pos(reader.input->pos)
        , end(reader.input->end)
    {
    }

    // Call this before every MAX_FILLS calls of Fill.
    static constexpr size_t MAX_FILLS = NInputBuffer::MIN_AVAILABLE / sizeof(quint64);
    [[gnu::always_inline]] inline void CheckInput()
    {
        if(this->end - this->pos < static_cast<ptrdiff_t>(NInputBuffer::MIN_AVAILABLE)) [[unlikely]]
        {
            NInputBuffer& input = *this->reader.input;
            input.pos = this->pos;
            input.Fill();
            this->pos = input.pos;
            this->end = input.end;
        }
    }

    // Makes at least NLsbBitReader::MIN_BITS bits available.
    [[gnu::always_inline]] inline void Fill()
    {
        this->bits |= qFromLittleEndian<quint64>(this->pos) << this->count;
        this->pos += (63 - this->count) >> 3;
        this->count |= NLsbBitReader::MIN_BITS;
    }

    // size must be at most 32.
    [[gnu::always_inline]] [[nodiscard]] inline quint32 Peek(unsigned size) const
    {
        return static_cast<quint32>(this->bits & ((1ULL << size) - 1));
    }

    [[gnu::always_inline]] inline void Drop(unsigned size)
    {
        this->bits >>= size;
        this->count -= size;
    }

    void Store()
    {
        this->reader.bits = this->bits;
        this->reader.count = this->count;
        this->reader.input->pos = this->pos;
    }

private:
    NLsbBitReader& reader;
    quint64 bits;
    unsigned count;
    const quint8* pos;
    const quint8* end;
};

}
