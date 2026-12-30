#include "NArjFastDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr unsigned MAX_LENGTH_BITS = 7;
constexpr unsigned MIN_OFFSET_BITS = 9;
constexpr unsigned MAX_OFFSET_BITS = 13;
constexpr quint32 MIN_MATCH = 3;
constexpr size_t MAX_MATCH = (size_t{ 1 } << (MAX_LENGTH_BITS + 1)) + MIN_MATCH;

}

NArjFastDecoder::NArjFastDecoder(NInputPtr input, size_t windowSize, quint64 size)
    : NWindowDecoder(windowSize, MAX_MATCH)
    , input(std::move(input))
    , bits(*this->input)
    , leftSize(size)
{
}

quint32 NArjFastDecoder::ReadNumber(unsigned minBits, unsigned maxBits)
{
    quint32 base = 0;
    unsigned width = minBits;
    while(width < maxBits && this->bits.Read(1) != 0)
    {
        base += 1U << width;
        width++;
    }
    const quint32 value = base + this->bits.Read(width);
    return value;
}

void NArjFastDecoder::Decode()
{
    while(this->writePos < this->writeLimit)
    {
        if(this->leftSize == 0)
        {
            this->isFinished = true;
            break;
        }
        const quint32 code = ReadNumber(0, MAX_LENGTH_BITS);
        if(code == 0)
        {
            this->window[this->writePos++] = static_cast<quint8>(this->bits.Read(8));
            this->leftSize--;
            continue;
        }
        const size_t length = static_cast<size_t>(std::min<quint64>(code - 1 + MIN_MATCH, this->leftSize));
        const size_t distance = size_t{ ReadNumber(MIN_OFFSET_BITS, MAX_OFFSET_BITS) } + 1;
        CopyMatch(distance, length);
        this->leftSize -= length;
    }
}

}
