#include "NAmigaLzxDecoder.h"

#include "NWordSwapSource.h"

namespace NoAdZip
{

namespace
{

constexpr size_t WINDOW_SIZE = 64 * 1024;
constexpr size_t SLOT_COUNT = 32; // for distances and for lengths
constexpr size_t MIN_MATCH = 3;
constexpr size_t MAX_MATCH = 64 * 1024 + MIN_MATCH;

// The numbers of a slot start at 2^n or 1.5 * 2^n and need n - 1 extra bits.
constexpr unsigned GetExtraBits(size_t slot)
{
    return slot < 4 ? 0 : static_cast<unsigned>(slot / 2 - 1);
}

constexpr size_t GetSlotBase(size_t slot)
{
    return slot < 4 ? slot : (2 + slot % 2) << (slot / 2 - 1);
}

}

NAmigaLzxDecoder::NAmigaLzxDecoder(NSourcePtr source, quint64 size)
    : NWindowDecoder(WINDOW_SIZE, MAX_MATCH)
    , input(MakeInput(std::make_unique<NWordSwapSource>(std::move(source), sizeof(quint16))))
    , bits(*this->input)
    , leftSize(size)
{
}

void NAmigaLzxDecoder::ReadBlockHeader()
{
    constexpr quint32 KIND_SAME_TABLE = 1;
    constexpr quint32 KIND_NEW_TABLE = 2;
    constexpr quint32 KIND_ALIGNED = 3;
    const quint32 kind = this->bits.Read(3);
    if(kind < KIND_SAME_TABLE || kind > KIND_ALIGNED || (kind == KIND_SAME_TABLE && !this->hasTable))
    {
        ThrowDamaged();
    }
    this->isAligned = kind == KIND_ALIGNED;
    if(this->isAligned)
    {
        std::array<quint8, 8> lengths{};
        for(quint8& length : lengths)
        {
            length = static_cast<quint8>(this->bits.Read(3));
        }
        this->alignedTable.Build(lengths);
    }
    this->blockLeft = this->bits.Read(8) << 16;
    this->blockLeft |= this->bits.Read(8) << 8;
    this->blockLeft |= this->bits.Read(8);
    if(kind >= KIND_NEW_TABLE)
    {
        const std::span<quint8> lengths(this->mainLengths);
        ReadLengths(lengths.first(BYTE_VALUES), true);
        ReadLengths(lengths.subspan(BYTE_VALUES), false);
        this->mainTable.Build(lengths);
        this->hasTable = true;
    }
    this->bits.CheckEnd();
}

void NAmigaLzxDecoder::ReadLengths(std::span<quint8> lengths, bool isForBytes)
{
    constexpr quint32 SHORT_ZEROS = 17;
    constexpr quint32 LONG_ZEROS = 18;
    constexpr quint32 REPEAT = 19;
    constexpr unsigned LENGTH_VALUES = 17;
    const size_t shortRun = isForBytes ? 4 : 3;
    std::array<quint8, 20> codeLengths{};
    for(quint8& length : codeLengths)
    {
        length = static_cast<quint8>(this->bits.Read(4));
    }
    NLsbHuffmanTable codes;
    codes.Build(codeLengths);

    size_t index = 0;
    while(index < lengths.size())
    {
        this->bits.Fill();
        quint32 symbol = codes.Decode(this->bits);
        size_t count = 1;
        quint8 length = 0;
        switch(symbol)
        {
        case SHORT_ZEROS:
            count = this->bits.Take(4) + shortRun;
            break;
        case LONG_ZEROS:
            count = isForBytes ? this->bits.Take(5) + 20 : this->bits.Take(6) + 19;
            break;
        case REPEAT:
            count = this->bits.Take(1) + shortRun;
            symbol = codes.Decode(this->bits);
            if(symbol >= SHORT_ZEROS)
            {
                ThrowDamaged();
            }
            [[fallthrough]];
        default:
            // The difference to the length in the previous block
            length = static_cast<quint8>((lengths[index] + LENGTH_VALUES - symbol) % LENGTH_VALUES);
            break;
        }
        if(count > lengths.size() - index)
        {
            ThrowDamaged();
        }
        std::ranges::fill(lengths.subspan(index, count), length);
        index += count;
    }
}

void NAmigaLzxDecoder::Decode()
{
    constexpr unsigned ALIGNED_BITS = 3;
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
            continue;
        }
        this->bits.Fill();
        const quint32 symbol = this->mainTable.Decode(this->bits);
        if(symbol < BYTE_VALUES)
        {
            this->window[this->writePos++] = static_cast<quint8>(symbol);
            this->leftSize--;
            this->blockLeft--;
            continue;
        }

        const size_t distanceSlot = (symbol - BYTE_VALUES) % SLOT_COUNT;
        const size_t lengthSlot = (symbol - BYTE_VALUES) / SLOT_COUNT;
        const unsigned extraBits = GetExtraBits(distanceSlot);
        size_t distance = GetSlotBase(distanceSlot);
        if(this->isAligned && extraBits >= ALIGNED_BITS)
        {
            distance += static_cast<size_t>(this->bits.Take(extraBits - ALIGNED_BITS)) << ALIGNED_BITS;
            distance += this->alignedTable.Decode(this->bits);
        }
        else
        {
            distance += this->bits.Take(extraBits);
        }
        if(distance == 0)
        {
            distance = this->lastDistance;
        }
        this->lastDistance = distance;
        this->bits.Fill();
        const size_t length = GetSlotBase(lengthSlot) + this->bits.Take(GetExtraBits(lengthSlot)) + MIN_MATCH;
        this->blockLeft -= std::min(length, this->blockLeft);

        const size_t count = static_cast<size_t>(std::min<quint64>(length, this->leftSize));
        if(distance <= this->writePos)
        {
            CopyMatch(distance, count);
        }
        else
        {
            for(size_t index = 0; index < count; index++)
            {
                this->window[this->writePos] = distance > this->writePos ? 0 : this->window[this->writePos - distance];
                this->writePos++;
            }
        }
        this->leftSize -= count;
    }
}

}
