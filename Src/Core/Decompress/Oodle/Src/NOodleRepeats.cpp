#include "NOodleRepeats.h"

namespace NoAdZip
{

void NOodleRepeats::ReadDistances(NOodleInput& input, size_t maxCount)
{
    constexpr quint8 HAS_SCALE = 0x80;
    constexpr quint8 SCALE_BASE = 127;
    if((input.Peek() & HAS_SCALE) != 0)
    {
        this->scale = input.ReadU8() - SCALE_BASE;
    }
    this->distanceCodes = NOodleArray::Read(input, maxCount);
    if(this->scale > 1)
    {
        this->distanceLows = NOodleArray::Read(input, this->distanceCodes.size());
        if(this->distanceLows.size() != this->distanceCodes.size())
        {
            ThrowDamaged();
        }
    }
}

void NOodleRepeats::ReadLengths(NOodleInput& input, size_t maxCount)
{
    this->lengthCodes = NOodleArray::Read(input, maxCount);
}

void NOodleRepeats::ReadBits(std::span<const quint8> data)
{
    constexpr quint8 IS_LONG = 255;
    constexpr quint32 MIN_LENGTH = 3;
    constexpr unsigned MAX_COUNT_BITS = 9;
    constexpr quint32 MAX_LONG_COUNT = 512;
    constexpr unsigned LONG_BITS = 7; // that each long length has at least
    constexpr unsigned MAX_LONG_BITS = 12;
    NFront front(data);
    NBack back(data);
    const unsigned countBits = back.CountZeros();
    if(countBits > MAX_COUNT_BITS)
    {
        ThrowDamaged();
    }
    back.Skip(countBits);
    const quint32 longCount = back.Read(countBits + 1) - 1;
    if(longCount > MAX_LONG_COUNT)
    {
        ThrowDamaged();
    }
    MakeDistances(front, back);

    const auto readLong = [](auto& bits)
    {
        const unsigned count = bits.CountZeros();
        if(count > MAX_LONG_BITS)
        {
            ThrowDamaged();
        }
        bits.Skip(count);
        const quint32 value = bits.Read(count + LONG_BITS) - (1U << (LONG_BITS - 1));
        return value;
    };
    quint32 longIndex = 0;
    this->lengths.reserve(this->lengthCodes.size());
    for(const quint8 code : this->lengthCodes)
    {
        quint32 length = code + MIN_LENGTH;
        if(code == IS_LONG)
        {
            length += longIndex % 2 == 0 ? readLong(front) : readLong(back);
            longIndex++;
        }
        this->lengths.push_back(length);
    }
    if(longIndex != longCount || front.GetUsedBytes() + back.GetUsedBytes() != data.size())
    {
        ThrowDamaged();
    }
}

void NOodleRepeats::MakeDistances(NFront& front, NBack& back)
{
    this->distances.reserve(this->distanceCodes.size());
    if(this->scale == 0)
    {
        constexpr quint32 FAR_FIRST = 0xF0;
        constexpr unsigned MIN_BITS = 4;
        constexpr quint32 NEAR_BASE = 248;
        constexpr quint32 FAR_BASE = 8322816;
        constexpr unsigned FAR_BITS = 12;
        const auto read = [](auto& bits, quint32 code)
        {
            quint32 distance = 0;
            if(code < FAR_FIRST)
            {
                const unsigned count = (code >> 4) + MIN_BITS;
                distance = ((1U << count | bits.Read(count)) << 4) + (code & 0xF) - NEAR_BASE;
            }
            else
            {
                const unsigned count = code - FAR_FIRST + MIN_BITS;
                const quint32 high = 1U << count | bits.Read(count);
                distance = (high << FAR_BITS) + bits.Read(FAR_BITS) + FAR_BASE;
            }
            return distance;
        };
        for(size_t index = 0; index < this->distanceCodes.size(); index++)
        {
            const quint32 code = this->distanceCodes[index];
            this->distances.push_back(index % 2 == 0 ? read(front, code) : read(back, code));
        }
        return;
    }
    constexpr unsigned MAX_BITS = 26;
    constexpr quint32 BASE = 8;
    const auto read = [](auto& bits, quint32 code)
    {
        const unsigned count = code >> 3;
        if(count > MAX_BITS)
        {
            ThrowDamaged();
        }
        const quint32 distance = ((BASE + (code & 7)) << count | bits.Read(count)) - BASE;
        return distance;
    };
    for(size_t index = 0; index < this->distanceCodes.size(); index++)
    {
        const quint32 code = this->distanceCodes[index];
        const quint32 distance = index % 2 == 0 ? read(front, code) : read(back, code);
        this->distances.push_back(this->scale > 1 ? distance * this->scale + this->distanceLows[index] : distance);
    }
}

}
