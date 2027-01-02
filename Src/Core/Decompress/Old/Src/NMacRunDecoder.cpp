#include "NMacRunDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint8 FIRST_MARK = 0x81;
constexpr quint8 SECOND_MARK = 0x82;
constexpr size_t MAX_REPEAT = 255;

}

NMacRunDecoder::NMacRunDecoder(NInputPtr input)
    : NWindowDecoder(0, MAX_REPEAT)
    , input(std::move(input))
{
}

std::optional<quint8> NMacRunDecoder::ReadByte()
{
    std::optional<quint8> byte = std::exchange(this->next, std::nullopt);
    if(!byte && !this->input->IsAtEnd())
    {
        byte = this->input->ReadU8();
    }
    return byte;
}

void NMacRunDecoder::Decode()
{
    const auto write = [this](const quint8 byte)
    {
        this->window[this->writePos] = byte;
        this->writePos++;
        this->last = byte;
    };
    while(this->writePos < this->writeLimit)
    {
        const std::optional<quint8> byte = ReadByte();
        if(!byte)
        {
            this->isFinished = true;
            break;
        }
        if(*byte != FIRST_MARK)
        {
            write(*byte);
            continue;
        }
        const std::optional<quint8> second = ReadByte();
        if(second != SECOND_MARK)
        {
            write(FIRST_MARK);
            this->next = second;
            continue;
        }
        const std::optional<quint8> count = ReadByte();
        if(!count)
        {
            this->isFinished = true;
            break;
        }
        if(*count == 0)
        {
            write(FIRST_MARK);
            write(SECOND_MARK);
        }
        else
        {
            // The count includes the byte that is already there.
            std::memset(this->window + this->writePos, this->last, *count - 1U);
            this->writePos += *count - 1U;
        }
    }
}

}
