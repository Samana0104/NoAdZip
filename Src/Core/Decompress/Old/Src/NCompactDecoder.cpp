#include "NCompactDecoder.h"

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 WINDOW_SIZE = 8192;
constexpr size_t MAX_MATCH = 63;

}

NCompactDecoder::NCompactDecoder(NInputPtr input, const quint64 size)
    : NWindowDecoder(WINDOW_SIZE, MAX_MATCH)
    , input(std::move(input))
    , bits(*this->input)
    , bitSize(size * 8)
{
}

template <size_t SYMBOLS>
void NCompactDecoder::ReadTable(NTable<SYMBOLS>& table)
{
    constexpr unsigned LENGTH_BITS = 4;
    constexpr unsigned COUNT_BITS = 8;
    std::array<quint8, SYMBOLS> lengths{};
    const size_t count = this->bits.Read(COUNT_BITS) * 2;
    if(count > SYMBOLS)
    {
        ThrowDamaged();
    }
    for(size_t symbol = 0; symbol < count; symbol++)
    {
        lengths[symbol] = static_cast<quint8>(this->bits.Read(LENGTH_BITS));
    }
    table.Build(lengths.data(), lengths.size());
}

void NCompactDecoder::ReadBlockHeader()
{
    ReadTable(this->byteTable);
    ReadTable(this->lengthTable);
    ReadTable(this->offsetTable);
    this->bits.AlignToByte();
    this->blockStart = this->input->GetOffset();
    this->blockCost = 0;
    this->hasBlock = true;
}

// The program reads two bytes at a time and throws away what it has read too far.
void NCompactDecoder::SkipBlockEnd()
{
    this->bits.AlignToByte();
    const bool isOdd = (this->input->GetOffset() - this->blockStart) % 2 != 0;
    const quint64 left = isOdd ? 3 : 2;
    for(quint64 index = 0; index < left && !this->input->IsAtEnd(); index++)
    {
        this->input->Skip(1);
    }
    this->hasBlock = false;
}

void NCompactDecoder::DecodeSymbol()
{
    constexpr quint32 BYTE_COST = 2;
    constexpr quint32 MATCH_COST = 3;
    constexpr unsigned LOW_BITS = 6;
    this->bits.Fill();
    if(this->bits.Take(1) != 0)
    {
        this->window[this->writePos] = static_cast<quint8>(this->byteTable.Decode(this->bits));
        this->writePos++;
        this->blockCost += BYTE_COST;
    }
    else
    {
        const size_t length = this->lengthTable.Decode(this->bits);
        const size_t high = this->offsetTable.Decode(this->bits);
        const size_t distance = high << LOW_BITS | this->bits.Take(LOW_BITS);
        // The program has a ring of bytes, in which 0 is the oldest one.
        CopyMatchOrZeros(distance == 0 ? WINDOW_SIZE : distance, length);
        this->blockCost += MATCH_COST;
    }
}

void NCompactDecoder::Decode()
{
    constexpr quint32 BLOCK_COST = 0x1FFF0;
    constexpr quint64 MAX_SYMBOL_BITS = 64; // and the bits that fill up the last two bytes
    while(this->writePos < this->writeLimit)
    {
        if(!this->hasBlock)
        {
            if(this->input->IsAtEnd())
            {
                this->isFinished = true;
                break;
            }
            ReadBlockHeader();
        }
        if(this->bits.GetBitOffset() + MAX_SYMBOL_BITS < this->bitSize) [[likely]]
        {
            DecodeSymbol();
        }
        else
        {
            // Nothing marks the end. The bits after the last symbol may look like another one, and the reader has to drop
            // what comes out of them.
            try
            {
                DecodeSymbol();
                this->bits.CheckEnd();
            }
            catch(const NArchiveError&)
            {
                this->isFinished = true;
                break;
            }
        }
        if(this->blockCost >= BLOCK_COST)
        {
            SkipBlockEnd();
        }
    }
}

}
