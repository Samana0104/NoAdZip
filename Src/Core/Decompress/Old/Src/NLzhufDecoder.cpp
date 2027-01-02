#include "NLzhufDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr size_t WINDOW_SIZE = 4096;
constexpr size_t BYTE_VALUES = 256;
constexpr size_t MIN_MATCH = 3;
constexpr size_t MAX_MATCH = 60;
constexpr unsigned LOW_OFFSET_BITS = 6;

}

NLzhufDecoder::NLzhufDecoder(NInputPtr input, quint64 size)
    : NWindowDecoder(WINDOW_SIZE, MAX_MATCH)
    , input(std::move(input))
    , bits(*this->input)
    , leftSize(size)
{
    NLzhufTree::BuildOffsets(this->offsetTable);
}

void NLzhufDecoder::Decode()
{
    while(this->writePos < this->writeLimit)
    {
        if(this->leftSize == 0)
        {
            this->isFinished = true;
            break;
        }
        const quint32 symbol = this->tree.DecodeSymbol(this->bits);
        if(symbol < BYTE_VALUES)
        {
            this->window[this->writePos++] = static_cast<quint8>(symbol);
            this->leftSize--;
            continue;
        }
        this->bits.Fill();
        size_t distance = this->offsetTable.Decode(this->bits) << LOW_OFFSET_BITS;
        distance += this->bits.Take(LOW_OFFSET_BITS) + 1;
        const size_t length = static_cast<size_t>(std::min<quint64>(symbol - BYTE_VALUES + MIN_MATCH, this->leftSize));
        for(size_t index = 0; index < length; index++)
        {
            // The window starts out full of spaces.
            this->window[this->writePos] = distance > this->writePos ? ' ' : this->window[this->writePos - distance];
            this->writePos++;
        }
        this->leftSize -= length;
    }
}

}
