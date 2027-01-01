#include "NLzhDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr unsigned MIN_WINDOW_BITS = 12;
constexpr unsigned MAX_WINDOW_BITS = 16;
constexpr size_t BYTE_VALUES = 256;
constexpr size_t MIN_MATCH = 3;
constexpr size_t MAX_MATCH = 256;
constexpr unsigned LENGTH_COUNT_BITS = 5;
constexpr unsigned CODE_COUNT_BITS = 9;
constexpr size_t LENGTH_GAP_POS = 3;

unsigned CheckWindowBits(unsigned windowBits)
{
    if(windowBits < MIN_WINDOW_BITS || windowBits > MAX_WINDOW_BITS)
    {
        ThrowDamaged();
    }
    return windowBits;
}

}

NLzhDecoder::NLzhDecoder(NInputPtr input, unsigned windowBits, quint64 size)
    : NLzhDecoder(std::move(input), size_t{ 1 } << CheckWindowBits(windowBits), windowBits + 1, windowBits > 13 ? 5 : 4, size)
{
}

NLzhDecoder::NLzhDecoder(NInputPtr input, size_t windowSize, size_t offsetSymbols, unsigned offsetCountBits, quint64 size)
    : NWindowDecoder(windowSize, MAX_MATCH)
    , input(std::move(input))
    , bits(*this->input)
    , leftSize(size)
    , offsetSymbols(std::min(offsetSymbols, MAX_OFFSET_SYMBOLS))
    , offsetCountBits(offsetCountBits)
{
}

void NLzhDecoder::ReadCodeTable()
{
    const size_t count = this->bits.Read(CODE_COUNT_BITS);
    if(count == 0)
    {
        this->codeTable.SetSingle(this->bits.Read(CODE_COUNT_BITS));
        return;
    }
    if(count > CODE_SYMBOLS)
    {
        ThrowDamaged();
    }
    std::array<quint8, CODE_SYMBOLS> lengths{};
    size_t index = 0;
    while(index < count)
    {
        this->bits.Fill();
        const quint32 symbol = this->lengthTable.Decode(this->bits);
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
            zeros = this->bits.Take(CODE_COUNT_BITS) + 20;
            break;
        default:
            lengths[index++] = static_cast<quint8>(symbol - 2);
            break;
        }
        if(zeros > lengths.size() - index)
        {
            ThrowDamaged();
        }
        index += zeros;
    }
    this->codeTable.Build(lengths);
}

void NLzhDecoder::ReadBlockHeader()
{
    constexpr quint32 MAX_BLOCK_SYMBOLS = 0x10000;
    this->blockLeft = this->bits.Read(16);
    if(this->blockLeft == 0)
    {
        this->blockLeft = MAX_BLOCK_SYMBOLS;
    }
    this->lengthTable.Read(this->bits, LENGTH_SYMBOLS, LENGTH_COUNT_BITS, LENGTH_GAP_POS);
    ReadCodeTable();
    this->offsetTable.Read(this->bits, this->offsetSymbols, this->offsetCountBits, std::nullopt);
}

void NLzhDecoder::CopyWithSpaces(size_t distance, size_t length)
{
    // The window starts out full of spaces.
    for(size_t index = 0; index < length; index++)
    {
        this->window[this->writePos] = distance > this->writePos ? ' ' : this->window[this->writePos - distance];
        this->writePos++;
    }
}

void NLzhDecoder::Decode()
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
        const quint32 symbol = this->codeTable.Decode(this->bits);
        if(symbol < BYTE_VALUES)
        {
            this->window[this->writePos++] = static_cast<quint8>(symbol);
            this->leftSize--;
            continue;
        }

        const quint32 offsetBits = this->offsetTable.Decode(this->bits);
        if(offsetBits >= MAX_OFFSET_SYMBOLS)
        {
            ThrowDamaged();
        }
        size_t distance = offsetBits;
        if(offsetBits > 1)
        {
            this->bits.Fill();
            distance = (size_t{ 1 } << (offsetBits - 1)) + this->bits.Take(offsetBits - 1);
        }
        distance++;
        const size_t length = static_cast<size_t>(std::min<quint64>(symbol - BYTE_VALUES + MIN_MATCH, this->leftSize));
        if(distance > this->writePos) [[unlikely]]
        {
            CopyWithSpaces(distance, length);
        }
        else
        {
            CopyMatch(distance, length);
        }
        this->leftSize -= length;
    }
}

}
