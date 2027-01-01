#include "NLzwEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr unsigned GROUP_SIZE = 8;
constexpr quint64 CHECK_INTERVAL = 10000;

}

NLzwEncoder::NLzwEncoder(unsigned maxBits, bool hasHeader)
    : maxBits(maxBits)
    , hasHeader(hasHeader)
    , table(size_t{ 1 } << TABLE_BITS)
{
}

size_t NLzwEncoder::GetBlockSize() const
{
    return 1024 * 1024;
}

void NLzwEncoder::Begin(NByteSink& sink)
{
    if(this->hasHeader)
    {
        constexpr quint8 HAS_CLEAR_CODE = 0x80;
        const std::array<quint8, 3> header{ 0x1F, 0x9D, static_cast<quint8>(HAS_CLEAR_CODE | this->maxBits) };
        sink.Write(header);
    }
}

NOrderedPool::NStep NLzwEncoder::Encode(std::span<const quint8> data, [[maybe_unused]] size_t historySize, [[maybe_unused]] bool isLast, NByteSink& sink)
{
    return [this, data, &sink]
    {
        for(const quint8 value : data)
        {
            AddByte(value);
        }
        sink.Write(this->out);
        this->out.clear();
        Advance(data.size());
    };
}

void NLzwEncoder::Finish(NByteSink& sink)
{
    if(this->current != NO_CODE)
    {
        WriteCode(this->current);
    }
    if(this->bitCount > 0)
    {
        this->out.push_back(static_cast<quint8>(this->bits));
    }
    sink.Write(this->out);
}

NLzwEncoder::NString& NLzwEncoder::Find(quint32 key)
{
    constexpr quint32 HASH_FACTOR = 0x9E3779B1;
    size_t place = (key * HASH_FACTOR) >> (32 - TABLE_BITS);
    // There is always room, because the table is much larger than the number of codes.
    while(this->table[place].key != key && this->table[place].key != NO_CODE)
    {
        place = (place + 1) & (this->table.size() - 1);
    }
    return this->table[place];
}

void NLzwEncoder::AddByte(quint8 value)
{
    this->readSize++;
    if(this->current == NO_CODE)
    {
        this->current = value;
        return;
    }
    const quint32 key = (this->current << 8) | value;
    NString& known = Find(key);
    if(known.key == key)
    {
        this->current = known.code;
        return;
    }
    WriteCode(this->current);
    this->current = value;
    if(this->nextCode < (1U << this->maxBits))
    {
        known = { key, this->nextCode };
        this->nextCode++;
    }
    else if(this->readSize >= this->nextCheck)
    {
        // The table is full. Starts again when it gets worse.
        this->nextCheck = this->readSize + CHECK_INTERVAL;
        const double ratio = static_cast<double>(this->readSize) / static_cast<double>(this->packedSize);
        if(ratio >= this->bestRatio)
        {
            this->bestRatio = ratio;
        }
        else
        {
            Clear();
        }
    }
}

void NLzwEncoder::WriteBits(quint32 value)
{
    this->bits |= static_cast<quint64>(value) << this->bitCount;
    this->bitCount += this->codeBits;
    this->groupPos = (this->groupPos + 1) % GROUP_SIZE;
    while(this->bitCount >= 8)
    {
        this->out.push_back(static_cast<quint8>(this->bits));
        this->bits >>= 8;
        this->bitCount -= 8;
        this->packedSize++;
    }
}

void NLzwEncoder::FillGroup()
{
    while(this->groupPos != 0)
    {
        WriteBits(0);
    }
}

void NLzwEncoder::WriteCode(quint32 code)
{
    if(this->readerCode >= (1U << this->codeBits) && this->codeBits < this->maxBits)
    {
        FillGroup();
        this->codeBits++;
    }
    WriteBits(code);
    if(!this->isFirst && this->readerCode < (1U << this->maxBits))
    {
        this->readerCode++;
    }
    this->isFirst = false;
}

void NLzwEncoder::Clear()
{
    WriteCode(CLEAR_CODE);
    FillGroup();
    std::ranges::fill(this->table, NString());
    this->nextCode = FIRST_CODE;
    this->readerCode = FIRST_CODE;
    this->codeBits = MIN_BITS;
    this->isFirst = true;
    this->bestRatio = 0;
    this->readSize = 0;
    this->packedSize = 0;
    this->nextCheck = 0;
}

}
