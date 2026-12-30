#pragma once

#include <QtEndian>

namespace NoAdZip
{

// Changes the addresses of calls and jumps in x86 code (the BCJ filter of 7z and xz).
// The encoder turns relative addresses into absolute ones, and the decoder turns them back.
template <bool IS_ENCODER>
class NX86Filter final
{
public:
    static constexpr size_t SIZE = 5; // opcode and address

    explicit NX86Filter(quint32 startOffset = 0)
        : position(startOffset)
        , previousPosition(startOffset - static_cast<quint32>(SIZE))
    {
    }

    // Converts as much of the data as possible and returns its size. The rest has to come again with the bytes that follow.
    // Calls that overlap an earlier opcode byte in a way that could not be undone are skipped.
    size_t Convert(quint8* data, size_t size)
    {
        constexpr std::array<bool, 8> IS_ALLOWED{ true, true, true, false, true, false, false, false };
        constexpr std::array<quint32, 8> BIT_NUMBERS{ 0, 1, 2, 2, 3, 3, 3, 3 };

        if(size < SIZE)
        {
            return 0;
        }
        if(this->position - this->previousPosition > SIZE)
        {
            this->previousPosition = this->position - static_cast<quint32>(SIZE);
        }

        size_t index = 0;
        while(index + SIZE <= size)
        {
            if(data[index] != CALL && data[index] != JUMP)
            {
                index++;
                continue;
            }

            const quint32 current = this->position + static_cast<quint32>(index);
            const quint32 gap = current - this->previousPosition;
            this->previousPosition = current;
            if(gap > SIZE)
            {
                this->previousMask = 0;
            }
            else
            {
                for(quint32 step = 0; step < gap; step++)
                {
                    this->previousMask = (this->previousMask & 0x77) << 1;
                }
            }

            const bool isNear = IsNearByte(data[index + 4]);
            const quint32 history = this->previousMask >> 1;
            if(isNear && history < 0x10 && IS_ALLOWED[history & 7])
            {
                quint32 address = qFromLittleEndian<quint32>(data + index + 1);
                quint32 result = 0;
                while(true)
                {
                    const quint32 next = current + static_cast<quint32>(SIZE);
                    result = IS_ENCODER ? address + next : address - next;
                    if(this->previousMask == 0)
                    {
                        break;
                    }
                    const quint32 shift = BIT_NUMBERS[history & 7] * 8;
                    if(!IsNearByte((result >> (24 - shift)) & 0xFF))
                    {
                        break;
                    }
                    address = result ^ static_cast<quint32>((1ULL << (32 - shift)) - 1);
                }
                result = (result & 0x01FFFFFF) | (0U - (result & 0x01000000));
                qToLittleEndian(result, data + index + 1);
                index += SIZE;
                this->previousMask = 0;
            }
            else
            {
                index++;
                this->previousMask |= isNear ? 0x11 : 0x01;
            }
        }
        this->position += static_cast<quint32>(index);
        return index;
    }

private:
    static constexpr quint8 CALL = 0xE8;
    static constexpr quint8 JUMP = 0xE9;

    // The highest byte of most addresses
    [[nodiscard]] static bool IsNearByte(quint32 value)
    {
        return value == 0 || value == 0xFF;
    }

    quint32 position;         // of the next data
    quint32 previousMask = 0; // which of the last bytes were opcodes
    quint32 previousPosition;
};

}
