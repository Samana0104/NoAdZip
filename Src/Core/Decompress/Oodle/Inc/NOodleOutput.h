#pragma once

#include "NArchiveError.h"

namespace NoAdZip
{

// Writes one chunk of plain bytes. Copies more than needed at once, so the buffer needs SLACK bytes behind its end.
class NOodleOutput final
{
public:
    static constexpr size_t SLACK = 16;

    // start: where the bytes begin that may be repeated. position, end: the chunk
    NOodleOutput(quint8* data, size_t start, size_t position, size_t end)
        : data(data)
        , start(start)
        , chunkStart(position)
        , position(position)
        , end(end)
    {
    }

    [[nodiscard]] bool IsFirst() const
    {
        return this->chunkStart == this->start;
    }

    // From the start of the chunk
    [[nodiscard]] size_t GetPosition() const
    {
        return this->position - this->chunkStart;
    }

    [[nodiscard]] size_t GetLeft() const
    {
        return this->end - this->position;
    }

    // For data whose size is not known: the chunk ends where its last literals end.
    void SetLeft(size_t left)
    {
        if(left > GetLeft())
        {
            ThrowDamaged();
        }
        this->end = this->position + left;
    }

    // How far back a repeat can start
    [[nodiscard]] size_t GetMaxDistance() const
    {
        return this->position - this->start;
    }

    [[nodiscard]] quint8 GetLast() const
    {
        return this->position > this->start ? this->data[this->position - 1] : quint8{ 0 };
    }

    // Takes the bytes off the front of literals.
    void Copy(std::span<const quint8>& literals, size_t count)
    {
        CheckLiterals(literals, count);
        if(count <= SLACK && literals.size() >= SLACK)
        {
            std::memcpy(this->data + this->position, literals.data(), SLACK);
        }
        else if(count > 0)
        {
            std::memcpy(this->data + this->position, literals.data(), count);
        }
        literals = literals.subspan(count);
        this->position += count;
    }

    // Writes the differences to the bytes that are distance before.
    void Add(std::span<const quint8>& literals, size_t count, size_t distance)
    {
        CheckLiterals(literals, count);
        CheckDistance(distance);
        quint8* const out = this->data + this->position;
        const quint8* const from = out - distance;
        const quint8* const values = literals.data();
        if(distance >= sizeof(quint64) && (literals.size() - count >= sizeof(quint64) || count % sizeof(quint64) == 0))
        {
            for(size_t index = 0; index < count; index += sizeof(quint64))
            {
                AddEight(out + index, from + index, values + index);
            }
        }
        else
        {
            for(size_t index = 0; index < count; index++)
            {
                out[index] = static_cast<quint8>(from[index] + values[index]);
            }
        }
        literals = literals.subspan(count);
        this->position += count;
    }

    void Write(quint8 value)
    {
        CheckSize(1);
        this->data[this->position] = value;
        this->position++;
    }

    void Add(quint8 value, size_t distance)
    {
        CheckSize(1);
        CheckDistance(distance);
        this->data[this->position] = static_cast<quint8>(this->data[this->position - distance] + value);
        this->position++;
    }

    void Repeat(size_t distance, size_t count)
    {
        CheckSize(count);
        CheckDistance(distance);
        quint8* const out = this->data + this->position;
        const quint8* const from = out - distance;
        if(distance >= SLACK)
        {
            for(size_t index = 0; index < count; index += SLACK)
            {
                std::memcpy(out + index, from + index, SLACK);
            }
        }
        else if(distance >= sizeof(quint64))
        {
            for(size_t index = 0; index < count; index += sizeof(quint64))
            {
                std::memcpy(out + index, from + index, sizeof(quint64));
            }
        }
        else
        {
            for(size_t index = 0; index < count; index++)
            {
                out[index] = from[index];
            }
        }
        this->position += count;
    }

private:
    void CheckSize(size_t count) const
    {
        if(count > this->end - this->position) [[unlikely]]
        {
            ThrowDamaged();
        }
    }

    void CheckLiterals(std::span<const quint8> literals, size_t count) const
    {
        if(count > literals.size()) [[unlikely]]
        {
            ThrowDamaged();
        }
        CheckSize(count);
    }

    void CheckDistance(size_t distance) const
    {
        if(distance == 0 || distance > this->position - this->start) [[unlikely]]
        {
            ThrowDamaged();
        }
    }

    // Adds eight bytes without carrying from one to the next.
    static void AddEight(quint8* out, const quint8* left, const quint8* right)
    {
        constexpr quint64 LOW_BITS = 0x7F7F7F7F7F7F7F7F;
        quint64 first = 0;
        quint64 second = 0;
        std::memcpy(&first, left, sizeof(first));
        std::memcpy(&second, right, sizeof(second));
        const quint64 sum = ((first & LOW_BITS) + (second & LOW_BITS)) ^ ((first ^ second) & ~LOW_BITS);
        std::memcpy(out, &sum, sizeof(sum));
    }

    quint8* data = nullptr;
    size_t start = 0;
    size_t chunkStart = 0;
    size_t position = 0;
    size_t end = 0;
};

}
