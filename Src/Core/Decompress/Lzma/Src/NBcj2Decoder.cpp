#include "NBcj2Decoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint8 OPCODE_CALL = 0xE8;
constexpr quint8 OPCODE_JUMP = 0xE9;
constexpr quint8 OPCODE_PREFIX = 0x0F; // before conditional jumps, 0x80 to 0x8F

}

NBcj2Decoder::NBcj2Decoder(NSourcePtr mainSource, NSourcePtr callSource, NSourcePtr jumpSource, NSourcePtr rangeSource)
    : main(std::move(mainSource))
    , calls(std::move(callSource))
    , jumps(std::move(jumpSource))
    , rangeInput(std::move(rangeSource))
{
    this->probs.fill(NRangeDecoder::PROB_START);
}

size_t NBcj2Decoder::Read(quint8* out, size_t size)
{
    if(!this->isStarted)
    {
        this->rangeInput.Fill();
        this->range.Start(this->rangeInput.pos);
        this->rangeInput.pos = this->range.pos;
        this->isStarted = true;
    }

    size_t done = 0;
    while(done < size)
    {
        if(this->addressLeft > 0)
        {
            out[done++] = this->address[this->address.size() - this->addressLeft];
            this->addressLeft--;
            this->position++;
            continue;
        }
        if(this->main.IsAtEnd())
        {
            break;
        }

        const size_t count = std::min(size - done, static_cast<size_t>(this->main.end - this->main.pos));
        const quint8* const data = this->main.pos;
        quint8 before = this->previous;
        size_t index = 0;
        bool isBranch = false;
        while(index < count && !isBranch)
        {
            const quint8 value = data[index];
            isBranch = (value & 0xFE) == OPCODE_CALL || (before == OPCODE_PREFIX && (value & 0xF0) == 0x80);
            out[done + index] = value;
            index++;
            if(!isBranch)
            {
                before = value;
            }
        }
        this->main.pos += index;
        this->position += static_cast<quint32>(index);
        done += index;
        this->previous = before;
        if(!isBranch)
        {
            continue;
        }

        const quint8 opcode = out[done - 1];
        this->previous = opcode;
        if(IsAddressMoved(opcode, before))
        {
            NInputBuffer& addresses = opcode == OPCODE_CALL ? this->calls : this->jumps;
            const quint32 absolute = addresses.ReadBe32();
            qToLittleEndian(absolute - (this->position + static_cast<quint32>(sizeof(quint32))), this->address.data());
            this->addressLeft = this->address.size();
            this->previous = this->address.back();
        }
    }
    return done;
}

bool NBcj2Decoder::IsAddressMoved(quint8 opcode, quint8 before)
{
    size_t index = 0;
    if(opcode == OPCODE_CALL)
    {
        index = 2 + size_t{ before };
    }
    else if(opcode == OPCODE_JUMP)
    {
        index = 1;
    }
    this->rangeInput.Fill();
    this->range.pos = this->rangeInput.pos;
    const bool isMoved = this->range.DecodeBit(this->probs[index]);
    this->rangeInput.pos = this->range.pos;
    return isMoved;
}

}
