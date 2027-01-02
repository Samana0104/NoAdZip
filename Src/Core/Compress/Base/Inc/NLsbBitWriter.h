#pragma once

#include <QtEndian>

#include "NFastBitWriter.h"

namespace NoAdZip
{

// Collects bits in memory, starting with the lowest bit of each byte (Deflate, Zstandard).
class NLsbBitWriter final
{
public:
    // Up to 32 bits. Higher bits of value must be 0.
    [[gnu::always_inline]] inline void Write(quint32 value, unsigned count)
    {
        this->bits |= static_cast<quint64>(value) << this->bitCount;
        this->bitCount += count;
        if(this->bitCount >= FLUSH_BITS)
        {
            Flush();
        }
    }

    // Calls write with a faster writer for up to maxSize bytes. It has to flush at the end.
    template <typename TWrite>
    void WriteFast(size_t maxSize, const TWrite& write)
    {
        const size_t start = this->bytes.size();
        this->bytes.resize(start + sizeof(quint32) + maxSize + NFastBitWriter::SLACK);
        NFastBitWriter writer(this->bytes.data() + start);
        writer.Write(this->bits, this->bitCount);
        writer.Flush();
        write(writer);
        this->bits = writer.GetBits();
        this->bitCount = writer.GetBitCount();
        this->bytes.resize(static_cast<size_t>(writer.GetPos() - this->bytes.data()));
    }

    // Fills the last byte with zeros.
    void Align()
    {
        this->bitCount = (this->bitCount + 7) & ~7U;
        while(this->bitCount > 0)
        {
            this->bytes.push_back(static_cast<quint8>(this->bits));
            this->bits >>= 8;
            this->bitCount -= 8;
        }
    }

    // Only when aligned
    void WriteBytes(std::span<const quint8> data)
    {
        this->bytes.insert(this->bytes.end(), data.begin(), data.end());
    }

    [[nodiscard]] quint64 GetBitCount() const
    {
        return this->bytes.size() * 8 + this->bitCount;
    }

    // Only when aligned
    [[nodiscard]] std::vector<quint8>& GetBytes()
    {
        return this->bytes;
    }

private:
    static constexpr unsigned FLUSH_BITS = 32;

    inline void Flush()
    {
        std::array<quint8, 4> part{};
        qToLittleEndian(static_cast<quint32>(this->bits), part.data());
        this->bytes.insert(this->bytes.end(), part.begin(), part.end());
        this->bits >>= FLUSH_BITS;
        this->bitCount -= FLUSH_BITS;
    }

    std::vector<quint8> bytes;
    quint64 bits = 0;
    unsigned bitCount = 0; // below 32 between the calls
};

}
