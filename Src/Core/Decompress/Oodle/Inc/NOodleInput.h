#pragma once

#include <QtEndian>

#include "NArchiveError.h"

namespace NoAdZip
{

// Reads packed bytes from the front. Reading past the end throws DAMAGED.
class NOodleInput final
{
public:
    explicit NOodleInput(std::span<const quint8> data)
        : data(data)
    {
    }

    [[nodiscard]] std::span<const quint8> Take(size_t size)
    {
        if(size > this->data.size())
        {
            ThrowDamaged();
        }
        const std::span<const quint8> bytes = this->data.first(size);
        this->data = this->data.subspan(size);
        return bytes;
    }

    [[nodiscard]] quint8 ReadU8()
    {
        const quint8 value = Take(1).front();
        return value;
    }

    [[nodiscard]] quint32 ReadBe(size_t size)
    {
        quint32 value = 0;
        for(const quint8 byte : Take(size))
        {
            value = value << 8 | byte;
        }
        return value;
    }

    [[nodiscard]] quint32 ReadLe(size_t size)
    {
        const std::span<const quint8> bytes = Take(size);
        quint32 value = 0;
        for(size_t index = size; index > 0; index--)
        {
            value = value << 8 | bytes[index - 1];
        }
        return value;
    }

    // Returns 0 at the end.
    [[nodiscard]] quint8 Peek() const
    {
        return this->data.empty() ? quint8{ 0 } : this->data.front();
    }

    [[nodiscard]] std::span<const quint8> GetRest() const
    {
        return this->data;
    }

private:
    std::span<const quint8> data;
};

// Reads bits from the highest one of each byte. isBackward: starts with the last byte
// Bits behind the end are zero, so check GetUsedBytes at the end.
template <bool isBackward>
class NOodleBits final
{
public:
    explicit NOodleBits(std::span<const quint8> data)
        : data(data)
    {
    }

    // The next 32 bits
    [[nodiscard]] quint32 Peek() const
    {
        const size_t start = this->position / 8;
        quint64 value = 0;
        if(start + sizeof(quint64) <= this->data.size())
        {
            if constexpr(isBackward)
            {
                value = qFromLittleEndian<quint64>(this->data.data() + this->data.size() - start - sizeof(quint64));
            }
            else
            {
                value = qFromBigEndian<quint64>(this->data.data() + start);
            }
        }
        else
        {
            for(size_t index = start; index < start + sizeof(quint64); index++)
            {
                value = value << 8 | (index < this->data.size() ? this->data[isBackward ? this->data.size() - 1 - index : index] : 0);
            }
        }
        return static_cast<quint32>(value << this->position % 8 >> 32);
    }

    void Skip(size_t count)
    {
        this->position += count;
    }

    // count: up to 32
    [[nodiscard]] quint32 Read(unsigned count)
    {
        const quint32 value = static_cast<quint32>(quint64{ Peek() } >> (32 - count));
        this->position += count;
        return value;
    }

    [[nodiscard]] unsigned CountZeros() const
    {
        const unsigned count = static_cast<unsigned>(std::countl_zero(Peek()));
        return count;
    }

    // How many zeros come before the next bit that is set. Skips all of them, and that bit.
    [[nodiscard]] unsigned ReadZeros()
    {
        unsigned total = 0;
        unsigned count = CountZeros();
        while(count == 32)
        {
            total += count;
            Skip(count);
            if(this->position / 8 >= this->data.size())
            {
                ThrowDamaged();
            }
            count = CountZeros();
        }
        Skip(count + 1);
        return total + count;
    }

    [[nodiscard]] size_t GetUsedBytes() const
    {
        return (this->position + 7) / 8;
    }

private:
    std::span<const quint8> data;
    size_t position = 0; // in bits
};

}
