#include "NShrinkDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 CONTROL_CODE = 256; // also the prefix of single bytes
constexpr quint16 FREE = 0xFFFF;

}

NShrinkDecoder::NShrinkDecoder(NInputPtr input, quint64 size)
    : NWindowDecoder(0, MAX_CODES + 1)
    , input(std::move(input))
    , bits(*this->input)
    , leftSize(size)
    , lastNewCode(CONTROL_CODE)
{
    this->prefixes.fill(FREE);
    for(size_t byte = 0; byte < CONTROL_CODE; byte++)
    {
        this->prefixes[byte] = CONTROL_CODE;
        this->suffixes[byte] = static_cast<quint8>(byte);
    }
}

void NShrinkDecoder::Decode()
{
    while(this->writePos < this->writeLimit && this->leftSize > 0)
    {
        const quint32 code = this->bits.Read(this->codeBits);
        this->bits.CheckEnd();
        if(code == CONTROL_CODE)
        {
            ReadControl();
            continue;
        }

        const size_t start = this->writePos;
        if(this->prefixes[code] != FREE)
        {
            const quint8 firstByte = WriteString(code);
            AddCode(firstByte);
        }
        else
        {
            // The code that is about to be made: the previous string and its first byte
            if(!this->previousCode)
            {
                ThrowDamaged();
            }
            const quint8 firstByte = WriteString(*this->previousCode);
            this->window[this->writePos++] = firstByte;
            AddCode(firstByte);
        }
        this->previousCode = code;

        const size_t length = this->writePos - start;
        if(length > this->leftSize)
        {
            ThrowDamaged();
        }
        this->leftSize -= length;
    }
    this->isFinished = this->leftSize == 0;
}

void NShrinkDecoder::ReadControl()
{
    constexpr quint32 LONGER_CODES = 1;
    constexpr quint32 CLEAR = 2;
    const quint32 action = this->bits.Read(this->codeBits);
    if(action == LONGER_CODES && this->codeBits < MAX_BITS)
    {
        this->codeBits++;
    }
    else if(action == CLEAR)
    {
        ClearLeaves();
    }
    else
    {
        ThrowDamaged();
    }
}

void NShrinkDecoder::ClearLeaves()
{
    std::array<bool, MAX_CODES> isPrefix{};
    for(size_t code = CONTROL_CODE + 1; code < MAX_CODES; code++)
    {
        if(this->prefixes[code] != FREE)
        {
            isPrefix[this->prefixes[code]] = true;
        }
    }
    for(size_t code = CONTROL_CODE + 1; code < MAX_CODES; code++)
    {
        if(!isPrefix[code])
        {
            this->prefixes[code] = FREE;
        }
    }
    this->lastNewCode = CONTROL_CODE;
}

quint8 NShrinkDecoder::WriteString(quint32 code)
{
    // The string is found from its end. Damaged data can make a circle, or lead to a code that was cleared.
    std::array<quint8, MAX_CODES> reversed;
    size_t length = 0;
    for(quint32 current = code; current != CONTROL_CODE; current = this->prefixes[current])
    {
        if(current == FREE || length == reversed.size())
        {
            ThrowDamaged();
        }
        reversed[length++] = this->suffixes[current];
    }
    std::reverse_copy(reversed.begin(), reversed.begin() + static_cast<ptrdiff_t>(length), this->window + this->writePos);
    this->writePos += length;
    return reversed[length - 1];
}

void NShrinkDecoder::AddCode(quint8 lastByte)
{
    if(!this->previousCode)
    {
        return;
    }
    do
    {
        this->lastNewCode++;
    } while(this->lastNewCode < MAX_CODES && this->prefixes[this->lastNewCode] != FREE);
    if(this->lastNewCode >= MAX_CODES)
    {
        this->lastNewCode = MAX_CODES - 1; // full until the next clearing
        return;
    }
    this->prefixes[this->lastNewCode] = static_cast<quint16>(*this->previousCode);
    this->suffixes[this->lastNewCode] = lastByte;
}

}
