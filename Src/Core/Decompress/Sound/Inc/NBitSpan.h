#pragma once

#include <QtEndian>

namespace NoAdZip
{

// Reads bits of data in memory, starting with the highest bit of each byte. The place is known, and can be set.
// Behind the end there are zeros.
class NBitSpan final
{
public:
    static constexpr unsigned MAX_BITS = 32; // for one call

    NBitSpan() = default;

    explicit NBitSpan(std::span<const quint8> data)
        : data(data)
    {
    }

    [[nodiscard]] quint32 Peek(unsigned count) const
    {
        const size_t start = this->pos / 8;
        quint64 bits = 0;
        if(start + sizeof(bits) <= this->data.size())
        {
            bits = qFromBigEndian<quint64>(this->data.data() + start);
        }
        else
        {
            for(size_t index = 0; index < sizeof(bits); index++)
            {
                bits = bits << 8 | (start + index < this->data.size() ? this->data[start + index] : 0U);
            }
        }
        // Two steps, because nothing can be shifted by all of its bits.
        return static_cast<quint32>(bits << this->pos % 8 >> 1 >> (63 - count));
    }

    void Skip(size_t count)
    {
        this->pos += count;
    }

    [[nodiscard]] quint32 Read(unsigned count)
    {
        const quint32 value = Peek(count);
        this->pos += count;
        return value;
    }

    [[nodiscard]] bool ReadFlag()
    {
        return Read(1) != 0;
    }

    [[nodiscard]] size_t GetPos() const // in bits
    {
        return this->pos;
    }

    void SetPos(size_t newPos)
    {
        this->pos = newPos;
    }

    [[nodiscard]] size_t GetSize() const // in bits
    {
        return this->data.size() * 8;
    }

    [[nodiscard]] bool IsPastEnd() const
    {
        return this->pos > GetSize();
    }

private:
    std::span<const quint8> data;
    size_t pos = 0;
};

}
