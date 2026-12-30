#include "NRunDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint8 REPEAT_MARK = 0x90;
constexpr size_t MAX_REPEAT = 255;

}

NRunDecoder::NRunDecoder(NInputPtr input)
    : NWindowDecoder(0, MAX_REPEAT)
    , input(std::move(input))
{
}

void NRunDecoder::Decode()
{
    while(this->writePos < this->writeLimit)
    {
        if(this->input->IsAtEnd())
        {
            this->isFinished = true;
            break;
        }
        const quint8 value = *this->input->pos++;
        if(value != REPEAT_MARK)
        {
            this->last = value;
            this->window[this->writePos++] = value;
            continue;
        }
        // The count includes the byte that is already there. A zero stands for the mark itself.
        const quint8 count = this->input->ReadU8();
        if(count == 0)
        {
            this->last = REPEAT_MARK;
            this->window[this->writePos++] = REPEAT_MARK;
        }
        else
        {
            std::memset(this->window + this->writePos, this->last, count - 1U);
            this->writePos += count - 1U;
        }
    }
}

}
