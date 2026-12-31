#pragma once

#include <QtEndian>

namespace NoAdZip
{

// The checksums of LZ4 (xxHash32) and Zstandard (xxHash64), with seed 0. TWord is quint32 or quint64.
template <typename TWord>
    requires(std::is_same_v<TWord, quint32> || std::is_same_v<TWord, quint64>)
class NXxHash final
{
public:
    void Reset()
    {
        *this = NXxHash();
    }

    void Update(const quint8* data, size_t size)
    {
        if(size == 0)
        {
            return; // data may be nullptr, which memcpy does not allow
        }
        this->totalSize += size;
        if(this->bufferSize > 0)
        {
            const size_t count = std::min(size, STRIPE_SIZE - this->bufferSize);
            std::memcpy(this->buffer.data() + this->bufferSize, data, count);
            this->bufferSize += count;
            data += count;
            size -= count;
            if(this->bufferSize < STRIPE_SIZE)
            {
                return;
            }
            AddStripe(this->buffer.data());
            this->bufferSize = 0;
        }
        while(size >= STRIPE_SIZE)
        {
            AddStripe(data);
            data += STRIPE_SIZE;
            size -= STRIPE_SIZE;
        }
        std::memcpy(this->buffer.data(), data, size);
        this->bufferSize = size;
    }

    [[nodiscard]] TWord GetResult() const
    {
        TWord hash = PRIME_5;
        if(this->totalSize >= STRIPE_SIZE)
        {
            hash = std::rotl(this->lanes[0], 1) + std::rotl(this->lanes[1], 7) + std::rotl(this->lanes[2], 12) + std::rotl(this->lanes[3], 18);
            if constexpr(IS_64)
            {
                for(const TWord lane : this->lanes)
                {
                    hash = (hash ^ Mix(0, lane)) * PRIME_1 + PRIME_4;
                }
            }
        }
        hash += static_cast<TWord>(this->totalSize);

        const quint8* data = this->buffer.data();
        size_t left = this->bufferSize;
        if constexpr(IS_64)
        {
            for(; left >= 8; left -= 8, data += 8)
            {
                hash = std::rotl(hash ^ Mix(0, qFromLittleEndian<quint64>(data)), 27) * PRIME_1 + PRIME_4;
            }
            if(left >= 4)
            {
                hash = std::rotl(hash ^ (qFromLittleEndian<quint32>(data) * PRIME_1), 23) * PRIME_2 + PRIME_3;
                left -= 4;
                data += 4;
            }
            for(; left > 0; left--, data++)
            {
                hash = std::rotl(hash ^ (*data * PRIME_5), 11) * PRIME_1;
            }
            hash = (hash ^ (hash >> 33)) * PRIME_2;
            hash = (hash ^ (hash >> 29)) * PRIME_3;
            hash ^= hash >> 32;
        }
        else
        {
            for(; left >= 4; left -= 4, data += 4)
            {
                hash = std::rotl(hash + qFromLittleEndian<quint32>(data) * PRIME_3, 17) * PRIME_4;
            }
            for(; left > 0; left--, data++)
            {
                hash = std::rotl(hash + *data * PRIME_5, 11) * PRIME_1;
            }
            hash = (hash ^ (hash >> 15)) * PRIME_2;
            hash = (hash ^ (hash >> 13)) * PRIME_3;
            hash ^= hash >> 16;
        }
        return hash;
    }

private:
    static constexpr bool IS_64 = sizeof(TWord) == sizeof(quint64);
    static constexpr size_t STRIPE_SIZE = sizeof(TWord) * 4;
    static constexpr TWord PRIME_1 = IS_64 ? static_cast<TWord>(0x9E3779B185EBCA87) : 0x9E3779B1;
    static constexpr TWord PRIME_2 = IS_64 ? static_cast<TWord>(0xC2B2AE3D27D4EB4F) : 0x85EBCA77;
    static constexpr TWord PRIME_3 = IS_64 ? static_cast<TWord>(0x165667B19E3779F9) : 0xC2B2AE3D;
    static constexpr TWord PRIME_4 = IS_64 ? static_cast<TWord>(0x85EBCA77C2B2AE63) : 0x27D4EB2F;
    static constexpr TWord PRIME_5 = IS_64 ? static_cast<TWord>(0x27D4EB2F165667C5) : 0x165667B1;

    [[nodiscard]] static TWord Mix(TWord lane, TWord input)
    {
        return std::rotl(lane + input * PRIME_2, IS_64 ? 31 : 13) * PRIME_1;
    }

    void AddStripe(const quint8* data)
    {
        for(size_t index = 0; index < this->lanes.size(); index++)
        {
            this->lanes[index] = Mix(this->lanes[index], qFromLittleEndian<TWord>(data + index * sizeof(TWord)));
        }
    }

    std::array<TWord, 4> lanes{ PRIME_1 + PRIME_2, PRIME_2, 0, TWord{ 0 } - PRIME_1 };
    std::array<quint8, STRIPE_SIZE> buffer{};
    size_t bufferSize = 0;
    quint64 totalSize = 0;
};

using NXxHash32 = NXxHash<quint32>;
using NXxHash64 = NXxHash<quint64>;

}
