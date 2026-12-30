#pragma once

#include <QtEndian>

namespace NoAdZip
{

// Collects bits in memory, starting with the highest bit of each byte (BZip2).
class NMsbBitWriter final
{
public:
    // Up to 32 bits. Higher bits of value must be 0.
    [[gnu::always_inline]] inline void Write(quint32 value, unsigned count)
    {
        this->bits = (this->bits << count) | value;
        this->bitCount += count;
        if(this->bitCount >= FLUSH_BITS)
        {
            Flush();
        }
    }

    // Appends all bits of another writer.
    void Append(const NMsbBitWriter& other)
    {
        size_t pos = 0;
        if(this->bitCount % 8 == 0)
        {
            TakeWholeBytes();
            this->bytes.insert(this->bytes.end(), other.bytes.begin(), other.bytes.end());
            pos = other.bytes.size();
        }
        for(; pos < other.bytes.size(); pos += 4) // the other writer only holds whole groups of 4 bytes
        {
            Write(qFromBigEndian<quint32>(other.bytes.data() + pos), FLUSH_BITS);
        }
        if(other.bitCount > 0)
        {
            Write(static_cast<quint32>(other.bits & ((1ULL << other.bitCount) - 1)), other.bitCount);
        }
    }

    // Fills the last byte with zeros.
    void Align()
    {
        const unsigned padding = (8 - this->bitCount % 8) % 8;
        this->bits <<= padding;
        this->bitCount += padding;
        TakeWholeBytes();
    }

    // The complete bytes so far. They are removed from the writer.
    [[nodiscard]] std::vector<quint8> TakeBytes()
    {
        std::vector<quint8> result = std::move(this->bytes);
        this->bytes.clear();
        return result;
    }

private:
    static constexpr unsigned FLUSH_BITS = 32;

    inline void Flush()
    {
        this->bitCount -= FLUSH_BITS;
        std::array<quint8, 4> part{};
        qToBigEndian(static_cast<quint32>(this->bits >> this->bitCount), part.data());
        this->bytes.insert(this->bytes.end(), part.begin(), part.end());
    }

    void TakeWholeBytes()
    {
        while(this->bitCount >= 8)
        {
            this->bitCount -= 8;
            this->bytes.push_back(static_cast<quint8>(this->bits >> this->bitCount));
        }
    }

    std::vector<quint8> bytes;
    quint64 bits = 0; // only the lowest bitCount bits are valid
    unsigned bitCount = 0;
};

}
