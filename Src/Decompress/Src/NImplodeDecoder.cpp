#include "NImplodeDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr unsigned BYTE_BITS = 8;
constexpr size_t LITERAL_COUNT = 256;
constexpr size_t LENGTH_COUNT = 64;
constexpr size_t DISTANCE_COUNT = 64;
constexpr size_t LARGE_WINDOW = 8 * 1024;
constexpr size_t SMALL_WINDOW = 4 * 1024;
constexpr size_t MAX_MATCH = LENGTH_COUNT - 1 + 255 + 3;

}

NImplodeDecoder::NImplodeDecoder(NInputPtr input, bool hasLargeWindow, bool hasLiteralCode, quint64 size)
    : NWindowDecoder(hasLargeWindow ? LARGE_WINDOW : SMALL_WINDOW, MAX_MATCH)
    , input(std::move(input))
    , bits(*this->input)
    , lowDistanceBits(hasLargeWindow ? 7 : 6)
    , hasLiteralCode(hasLiteralCode)
    , leftSize(size)
{
}

void NImplodeDecoder::Decode()
{
    if(!this->hasTables)
    {
        if(this->hasLiteralCode)
        {
            ReadTable(this->literalTable, LITERAL_COUNT);
        }
        ReadTable(this->lengthTable, LENGTH_COUNT);
        ReadTable(this->distanceTable, DISTANCE_COUNT);
        this->hasTables = true;
    }

    const size_t minMatch = this->hasLiteralCode ? 3 : 2;
    while(this->writePos < this->writeLimit && this->leftSize > 0)
    {
        this->bits.Fill();
        size_t length = 1;
        if(this->bits.Take(1) == 1)
        {
            const quint32 literal = this->hasLiteralCode ? this->literalTable.Decode(this->bits) : this->bits.Take(BYTE_BITS);
            this->window[this->writePos++] = static_cast<quint8>(literal);
        }
        else
        {
            const size_t lowDistance = this->bits.Take(this->lowDistanceBits);
            const size_t distance = (static_cast<size_t>(this->distanceTable.Decode(this->bits)) << this->lowDistanceBits) + lowDistance + 1;
            length = this->lengthTable.Decode(this->bits);
            if(length == LENGTH_COUNT - 1)
            {
                length += this->bits.Take(BYTE_BITS);
            }
            length = static_cast<size_t>(std::min<quint64>(length + minMatch, this->leftSize));
            CopyMatchOrZeros(distance, length);
        }
        this->leftSize -= length;
        this->bits.CheckEnd();
    }
    this->isFinished = this->leftSize == 0;
}

void NImplodeDecoder::ReadTable(NLsbHuffmanTable& table, size_t symbolCount)
{
    // Runs of codes with the same length
    std::vector<quint8> lengths;
    const size_t runCount = this->bits.Read(BYTE_BITS) + 1;
    for(size_t run = 0; run < runCount; run++)
    {
        const quint32 value = this->bits.Read(BYTE_BITS);
        lengths.insert(lengths.end(), (value >> 4) + 1, static_cast<quint8>((value & 0x0F) + 1));
    }
    this->bits.CheckEnd();
    if(lengths.size() != symbolCount)
    {
        ThrowDamaged();
    }
    table.Build(lengths, true);
}

}
