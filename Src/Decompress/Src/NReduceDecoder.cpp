#include "NReduceDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr unsigned BYTE_BITS = 8;
constexpr unsigned MAX_FACTOR = 4;
constexpr size_t MIN_MATCH = 3;
constexpr size_t MAX_MATCH = 127 + 255 + MIN_MATCH;
constexpr size_t WINDOW_SIZE = size_t{ 256 } << MAX_FACTOR;
constexpr quint8 MATCH_MARK = 144;

}

NReduceDecoder::NReduceDecoder(NInputPtr input, unsigned factor, quint64 size)
    : NWindowDecoder(WINDOW_SIZE, MAX_MATCH)
    , input(std::move(input))
    , bits(*this->input)
    , lengthBits(BYTE_BITS - factor)
    , leftSize(size)
{
}

void NReduceDecoder::Decode()
{
    if(!this->hasFollowers)
    {
        ReadFollowers();
        this->hasFollowers = true;
    }
    const quint32 maxShortLength = (1U << this->lengthBits) - 1;
    while(this->writePos < this->writeLimit && this->leftSize > 0)
    {
        const quint8 byte = ReadByte();
        const quint8 matchByte = byte == MATCH_MARK ? ReadByte() : quint8{ 0 };
        size_t length = 1;
        if(matchByte == 0)
        {
            this->window[this->writePos++] = byte;
        }
        else
        {
            length = matchByte & maxShortLength;
            if(length == maxShortLength)
            {
                length += ReadByte();
            }
            length += MIN_MATCH;
            const size_t distance = (static_cast<size_t>(matchByte >> this->lengthBits) << BYTE_BITS) + ReadByte() + 1;
            length = static_cast<size_t>(std::min<quint64>(length, this->leftSize));
            CopyMatchOrZeros(distance, length);
        }
        this->leftSize -= length;
        this->bits.CheckEnd();
    }
    this->isFinished = this->leftSize == 0;
}

void NReduceDecoder::ReadFollowers()
{
    constexpr unsigned COUNT_BITS = 6;
    for(size_t byte = this->followers.size(); byte-- > 0;)
    {
        NFollowers& set = this->followers[byte];
        const quint32 count = this->bits.Read(COUNT_BITS);
        if(count > MAX_FOLLOWERS)
        {
            ThrowDamaged();
        }
        set.count = static_cast<quint8>(count);
        set.indexBits = static_cast<quint8>(std::max(std::bit_width(std::max(count, 1U) - 1), 1));
        for(size_t index = 0; index < count; index++)
        {
            set.bytes[index] = static_cast<quint8>(this->bits.Read(BYTE_BITS));
        }
    }
    this->bits.CheckEnd();
}

quint8 NReduceDecoder::ReadByte()
{
    const NFollowers& set = this->followers[this->lastByte];
    this->bits.Fill();
    quint8 byte = 0;
    if(set.count == 0 || this->bits.Take(1) == 1)
    {
        byte = static_cast<quint8>(this->bits.Take(BYTE_BITS));
    }
    else
    {
        const quint32 index = this->bits.Take(set.indexBits);
        if(index >= set.count)
        {
            ThrowDamaged();
        }
        byte = set.bytes[index];
    }
    this->lastByte = byte;
    return byte;
}

}
