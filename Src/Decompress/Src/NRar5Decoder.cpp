#include "NRar5Decoder.h"

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

constexpr size_t MAX_MATCH = 4100;
constexpr size_t SMALL_DISTANCE_SYMBOLS = 64;
constexpr quint32 MAX_FILTER_SIZE = 4 * 1024 * 1024;

constexpr quint32 BYTE_VALUES = 256;
constexpr quint32 SYMBOL_FILTER = 256;
constexpr quint32 SYMBOL_REPEAT = 257; // the last match again
constexpr quint32 SYMBOL_LAST_DISTANCE = 258;
constexpr quint32 SYMBOL_MATCH = 262;

}

NRar5Decoder::NRar5Decoder(quint64 windowSize, bool isLarge)
    : NRarDecoder(windowSize, MAX_MATCH)
    , distanceSymbols(isLarge ? MAX_DISTANCE_SYMBOLS : SMALL_DISTANCE_SYMBOLS)
{
}

void NRar5Decoder::OnFileStart()
{
    ReadBlockHeader();
}

void NRar5Decoder::OnFileEnd()
{
    // The blocks that are left hold no data, but maybe tables for the next file.
    while(!this->isLastBlock && this->bits->GetBitOffset() >= this->blockEnd && !IsDataEnd())
    {
        ReadBlockHeader();
    }
}

void NRar5Decoder::ReadBlockHeader()
{
    constexpr quint8 CHECK_START = 0x5A;
    constexpr quint8 FLAG_LAST = 0x40;
    constexpr quint8 FLAG_TABLES = 0x80;
    this->bits->AlignToByte();
    const quint8 flags = this->input->ReadU8();
    const quint8 check = this->input->ReadU8();
    const unsigned sizeBytes = ((flags >> 3) & 3) + 1U;
    const unsigned lastBits = (flags & 7) + 1U; // used in the last byte
    if(sizeBytes > 3)
    {
        ThrowDamaged();
    }
    quint32 size = 0;
    quint8 sum = CHECK_START ^ flags;
    for(unsigned index = 0; index < sizeBytes; index++)
    {
        const quint8 value = this->input->ReadU8();
        size |= static_cast<quint32>(value) << (8 * index);
        sum ^= value;
    }
    if(sum != check || size == 0)
    {
        ThrowDamaged();
    }
    this->blockEnd = this->bits->GetBitOffset() + (quint64{ size } - 1) * 8 + lastBits;
    this->isLastBlock = (flags & FLAG_LAST) != 0;
    if((flags & FLAG_TABLES) != 0)
    {
        ReadTables();
        this->hasTables = true;
    }
    if(!this->hasTables)
    {
        ThrowDamaged();
    }
}

void NRar5Decoder::ReadTables()
{
    constexpr size_t SMALL_SYMBOLS = 20;
    constexpr quint32 LONGEST = 15;
    std::array<quint8, SMALL_SYMBOLS> smallLengths{};
    size_t index = 0;
    while(index < smallLengths.size())
    {
        const quint32 length = this->bits->Read(4);
        const quint32 zeros = length == LONGEST ? this->bits->Read(4) : 0;
        if(zeros == 0)
        {
            smallLengths[index++] = static_cast<quint8>(length);
        }
        else
        {
            index += zeros + 2;
        }
    }
    NHuffmanTable<SMALL_SYMBOLS, 8, MAX_CODE_BITS> smallTable;
    smallTable.Build(smallLengths.data(), smallLengths.size());

    constexpr quint32 REPEAT_SHORT = 16;
    constexpr quint32 REPEAT_LONG = 17;
    constexpr quint32 ZEROS_SHORT = 18;
    std::array<quint8, CODE_SYMBOLS + MAX_DISTANCE_SYMBOLS + LOW_DISTANCE_SYMBOLS + LENGTH_SYMBOLS> lengths{};
    const size_t total = CODE_SYMBOLS + this->distanceSymbols + LOW_DISTANCE_SYMBOLS + LENGTH_SYMBOLS;
    index = 0;
    while(index < total)
    {
        this->bits->Fill();
        const quint32 symbol = smallTable.Decode(*this->bits);
        if(symbol < REPEAT_SHORT)
        {
            lengths[index++] = static_cast<quint8>(symbol);
            continue;
        }
        const bool isShort = symbol == REPEAT_SHORT || symbol == ZEROS_SHORT;
        const size_t count = std::min<size_t>(isShort ? this->bits->Take(3) + 3 : this->bits->Take(7) + 11, total - index);
        quint8 value = 0;
        if(symbol <= REPEAT_LONG)
        {
            if(index == 0)
            {
                ThrowDamaged();
            }
            value = lengths[index - 1];
        }
        std::fill_n(lengths.begin() + static_cast<ptrdiff_t>(index), count, value);
        index += count;
    }
    const quint8* next = lengths.data();
    this->codeTable.Build(next, CODE_SYMBOLS);
    next += CODE_SYMBOLS;
    this->distanceTable.Build(next, this->distanceSymbols);
    next += this->distanceSymbols;
    this->lowDistanceTable.Build(next, LOW_DISTANCE_SYMBOLS);
    next += LOW_DISTANCE_SYMBOLS;
    this->lengthTable.Build(next, LENGTH_SYMBOLS);
}

quint32 NRar5Decoder::ReadFilterNumber()
{
    const quint32 byteCount = this->bits->Read(2) + 1;
    quint32 value = 0;
    for(quint32 index = 0; index < byteCount; index++)
    {
        value |= this->bits->Read(8) << (8 * index);
    }
    return value;
}

void NRar5Decoder::ReadFilter()
{
    constexpr std::array<NRarFilterKind, 4> KINDS{ NRarFilterKind::DELTA, NRarFilterKind::X86, NRarFilterKind::X86_WITH_JUMP, NRarFilterKind::ARM };
    NRarFilter filter;
    filter.start = ReadFilterNumber();
    filter.size = ReadFilterNumber();
    filter.hasAddressWrap = true;
    const quint32 kind = this->bits->Read(3);
    if(kind >= KINDS.size() || filter.size > MAX_FILTER_SIZE)
    {
        ThrowDamaged();
    }
    filter.kind = KINDS[kind];
    if(filter.kind == NRarFilterKind::DELTA)
    {
        filter.channels = this->bits->Read(5) + 1;
    }
    AddFilter(filter);
}

inline size_t NRar5Decoder::ReadLength(quint32 symbol)
{
    constexpr quint32 DIRECT_LENGTHS = 8;
    size_t length = symbol + 2;
    if(symbol >= DIRECT_LENGTHS)
    {
        const unsigned extraBits = symbol / 4 - 1;
        length = (size_t{ 4 | (symbol & 3) } << extraBits) + 2 + this->bits->Take(extraBits);
    }
    return length;
}

inline size_t NRar5Decoder::ReadDistance()
{
    constexpr quint32 DIRECT_DISTANCES = 4;
    constexpr unsigned LOW_BITS = 4;
    const quint32 symbol = this->distanceTable.Decode(*this->bits);
    size_t distance = symbol + 1;
    if(symbol >= DIRECT_DISTANCES)
    {
        const unsigned extraBits = symbol / 2 - 1;
        distance = (size_t{ 2 | (symbol & 1) } << extraBits) + 1;
        this->bits->Fill();
        if(extraBits < LOW_BITS)
        {
            distance += this->bits->Take(extraBits);
        }
        else
        {
            // The lowest bits have a code of their own.
            unsigned highBits = extraBits - LOW_BITS;
            size_t high = 0;
            if(highBits > 32)
            {
                high = size_t{ this->bits->Take(highBits - 32) } << 32;
                this->bits->Fill();
                highBits = 32;
            }
            if(highBits > 0)
            {
                high |= this->bits->Take(highBits);
            }
            this->bits->Fill();
            distance += (high << LOW_BITS) + this->lowDistanceTable.Decode(*this->bits);
        }
    }
    return distance;
}

void NRar5Decoder::DecodeUntil(size_t stopPos)
{
    // Longer distances need longer matches to be worth it.
    constexpr size_t FAR_DISTANCE = 0x100;
    constexpr size_t FARTHER_DISTANCE = 0x2000;
    constexpr size_t FARTHEST_DISTANCE = 0x40000;
    while(this->writePos < stopPos)
    {
        this->bits->Fill();
        if(this->bits->GetBitOffset() >= this->blockEnd) [[unlikely]]
        {
            if(this->isLastBlock)
            {
                break;
            }
            ReadBlockHeader();
            continue;
        }
        const quint32 symbol = this->codeTable.Decode(*this->bits);
        if(symbol < BYTE_VALUES)
        {
            this->window[this->writePos++] = static_cast<quint8>(symbol);
        }
        else if(symbol >= SYMBOL_MATCH)
        {
            size_t length = ReadLength(symbol - SYMBOL_MATCH);
            const size_t distance = ReadDistance();
            length += (distance > FAR_DISTANCE ? 1 : 0) + (distance > FARTHER_DISTANCE ? 1 : 0) + (distance > FARTHEST_DISTANCE ? 1 : 0);
            this->lastDistances = { distance, this->lastDistances[0], this->lastDistances[1], this->lastDistances[2] };
            this->lastLength = length;
            CopyMatch(distance, length);
        }
        else if(symbol == SYMBOL_FILTER)
        {
            ReadFilter();
        }
        else if(symbol == SYMBOL_REPEAT)
        {
            if(this->lastLength != 0)
            {
                CopyMatch(this->lastDistances[0], this->lastLength);
            }
        }
        else
        {
            const size_t index = symbol - SYMBOL_LAST_DISTANCE;
            const size_t distance = this->lastDistances[index];
            std::copy_backward(this->lastDistances.begin(), this->lastDistances.begin() + static_cast<ptrdiff_t>(index), this->lastDistances.begin() + static_cast<ptrdiff_t>(index) + 1);
            this->lastDistances[0] = distance;
            const quint32 lengthSymbol = this->lengthTable.Decode(*this->bits);
            this->lastLength = ReadLength(lengthSymbol);
            CopyMatch(distance, this->lastLength);
        }
    }
}

}
