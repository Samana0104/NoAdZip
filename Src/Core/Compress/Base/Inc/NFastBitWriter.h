#pragma once

#include <QtEndian>

namespace NoAdZip
{

// Writes bits into memory that is large enough, starting with the lowest bit of each byte. Much faster than NLsbBitWriter, but the
// caller counts the bits: at most 56 between two calls of Flush.
class NFastBitWriter final
{
public:
    static constexpr size_t SLACK = 8; // Flush may write this many bytes past the end.

    explicit NFastBitWriter(quint8* out)
        : out(out)
    {
    }

    // Higher bits of value must be 0.
    [[gnu::always_inline]] inline void Write(quint64 value, unsigned count)
    {
        this->bits |= value << this->bitCount;
        this->bitCount += count;
    }

    [[gnu::always_inline]] inline void Flush()
    {
        qToLittleEndian(this->bits, this->out);
        this->out += this->bitCount / 8;
        this->bits >>= this->bitCount & ~7U;
        this->bitCount %= 8;
    }

    [[nodiscard]] quint8* GetPos() const
    {
        return this->out;
    }

    // The bits that are not in the memory yet, fewer than 8 after Flush
    [[nodiscard]] quint64 GetBits() const
    {
        return this->bits;
    }

    [[nodiscard]] unsigned GetBitCount() const
    {
        return this->bitCount;
    }

    // Fills the last byte with zeros. Returns the end of the data.
    [[nodiscard]] quint8* Finish()
    {
        Flush();
        this->out += this->bitCount > 0 ? 1 : 0;
        this->bits = 0;
        this->bitCount = 0;
        return this->out;
    }

private:
    quint8* out;
    quint64 bits = 0;
    unsigned bitCount = 0;
};

}
