#include "NSqzDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr size_t WINDOW_SIZE = 32 * 1024;
constexpr size_t BYTE_VALUES = 256;
constexpr size_t MIN_MATCH = 3;
constexpr size_t MAX_MATCH = 512;
constexpr size_t SPACE_COUNT = 64; // the window ends with this many spaces at the start

}

NSqzDecoder::NSqzDecoder(NInputPtr input, unsigned method, quint64 size)
    : NWindowDecoder(WINDOW_SIZE, MAX_MATCH)
    , input(std::move(input))
    , bits(*this->input)
    , hasLengthSlots(method >= 3)
    , hasDistanceSlots(method % 2 == 0)
    , leftSize(size)
{
}

void NSqzDecoder::ReadMainCode()
{
    constexpr unsigned COUNT_BITS = 9;
    const size_t count = this->bits.Read(COUNT_BITS);
    if(count == 0)
    {
        this->mainCode.SetSingle(this->bits.Read(COUNT_BITS));
        return;
    }
    std::array<quint8, MAIN_SYMBOLS> lengths{};
    size_t index = 0;
    while(index < count)
    {
        this->bits.Fill();
        const quint32 symbol = this->lengthCode.Decode(this->bits);
        size_t zeros = 0;
        switch(symbol)
        {
        case 0:
            zeros = 1;
            break;
        case 1:
            zeros = this->bits.Take(4) + 3;
            break;
        case 2:
        {
            constexpr quint32 MORE = 0x7F;
            quint32 part = MORE;
            zeros = 20;
            while(part == MORE && zeros < MAIN_SYMBOLS)
            {
                part = this->bits.Read(7);
                zeros += part;
            }
            break;
        }
        default:
            lengths[index++] = static_cast<quint8>(symbol - 2);
            break;
        }
        index += std::min(zeros, count - index);
    }
    this->mainCode.Build(lengths);
}

void NSqzDecoder::ReadBlockHeader()
{
    constexpr unsigned COUNT_BITS = 5;
    constexpr size_t GAP_POS = 3;
    this->blockLeft = this->bits.Read(14);
    if(this->blockLeft == 0)
    {
        ThrowDamaged();
    }
    this->lengthCode.Read(this->bits, LENGTH_SYMBOLS, COUNT_BITS, GAP_POS);
    ReadMainCode();
    this->distanceCode.Read(this->bits, DISTANCE_SYMBOLS, COUNT_BITS, std::nullopt);
}

size_t NSqzDecoder::ReadLength(quint32 symbol)
{
    constexpr quint32 FIRST_PAIR = 192; // from here on, a symbol of methods 1 and 2 stands for two lengths
    const quint32 slot = symbol - BYTE_VALUES;
    size_t length = slot;
    if(this->hasLengthSlots)
    {
        // The first eight slots have one length each, the others 2^n lengths.
        if(slot >= 32)
        {
            ThrowDamaged();
        }
        if(slot >= 8)
        {
            const unsigned extraBits = slot / 4 - 1;
            length = ((4 + slot % 4) << extraBits) + this->bits.Take(extraBits);
        }
    }
    else if(slot >= FIRST_PAIR)
    {
        length = (slot - FIRST_PAIR) * 2 + this->bits.Take(1) + FIRST_PAIR;
    }
    return length + MIN_MATCH;
}

size_t NSqzDecoder::ReadDistance()
{
    constexpr quint32 MAX_POWER = 15;
    this->bits.Fill();
    const quint32 symbol = this->distanceCode.Decode(this->bits);
    size_t distance = symbol;
    this->bits.Fill();
    if(!this->hasDistanceSlots)
    {
        if(symbol > MAX_POWER + 1)
        {
            ThrowDamaged();
        }
        if(symbol >= 2)
        {
            distance = (size_t{ 1 } << (symbol - 1)) + this->bits.Take(symbol - 1);
        }
    }
    else if(symbol >= 5)
    {
        const unsigned extraBits = (symbol - 3) / 2;
        distance = (size_t{ 2 + (symbol + 1) % 2 } << extraBits) + 1 + this->bits.Take(extraBits);
    }
    return distance + 1;
}

void NSqzDecoder::Decode()
{
    while(this->writePos < this->writeLimit)
    {
        if(this->leftSize == 0)
        {
            this->isFinished = true;
            break;
        }
        if(this->blockLeft == 0)
        {
            ReadBlockHeader();
        }
        this->blockLeft--;
        this->bits.Fill();
        const quint32 symbol = this->mainCode.Decode(this->bits);
        if(symbol < BYTE_VALUES)
        {
            this->window[this->writePos++] = static_cast<quint8>(symbol);
            this->leftSize--;
            continue;
        }
        const size_t length = static_cast<size_t>(std::min<quint64>(ReadLength(symbol), this->leftSize));
        const size_t distance = ReadDistance();
        for(size_t index = 0; index < length; index++)
        {
            quint8 value = 0;
            if(distance <= this->writePos)
            {
                value = this->window[this->writePos - distance];
            }
            else if(distance - this->writePos <= SPACE_COUNT)
            {
                value = ' ';
            }
            this->window[this->writePos++] = value;
        }
        this->leftSize -= length;
    }
}

}
