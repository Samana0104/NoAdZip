#pragma once

#include "NBitSpan.h"

namespace NoAdZip
{

// Reads the bits of Vorbis, which starts with the lowest bit of each byte. Behind the end there are zeros.
class NVorbisBits final
{
public:
    explicit NVorbisBits(std::span<const quint8> data)
        : data(data.size())
    {
        std::ranges::transform(data, this->data.begin(), [](quint8 byte)
                               {
                                   return static_cast<quint8>(Reverse(byte) >> 24);
                               });
        this->bits = NBitSpan(this->data);
    }

    NVorbisBits(const NVorbisBits&) = delete;
    NVorbisBits& operator=(const NVorbisBits&) = delete;

    // Up to 32 bits
    [[nodiscard]] quint32 Read(unsigned count)
    {
        return count == 0 ? 0 : Reverse(this->bits.Read(count)) >> (32 - count);
    }

    [[nodiscard]] bool ReadFlag()
    {
        return this->bits.ReadFlag();
    }

    // The same bits in the order of the codes, which start with their highest bit
    [[nodiscard]] NBitSpan& GetCodes()
    {
        return this->bits;
    }

    [[nodiscard]] bool IsPastEnd() const
    {
        return this->bits.IsPastEnd();
    }

private:
    [[nodiscard]] static constexpr quint32 Reverse(quint32 value)
    {
        value = (value & 0x55555555) << 1 | (value >> 1 & 0x55555555);
        value = (value & 0x33333333) << 2 | (value >> 2 & 0x33333333);
        value = (value & 0x0F0F0F0F) << 4 | (value >> 4 & 0x0F0F0F0F);
        value = (value & 0x00FF00FF) << 8 | (value >> 8 & 0x00FF00FF);
        return value << 16 | value >> 16;
    }

    std::vector<quint8> data; // with the bits of each byte the other way round
    NBitSpan bits;
};

}
