#include "NRar2Decoder.h"

#include "NArchiveError.h"
#include "NRarTables.h"

namespace NoAdZip
{

namespace
{

constexpr size_t MAX_MATCH = 300;

constexpr quint32 BYTE_VALUES = 256;
constexpr quint32 AUDIO_BLOCK_END = 256;
constexpr quint32 SYMBOL_REPEAT = 256; // the last match again
constexpr quint32 SYMBOL_SHORT_MATCH = 261;
constexpr quint32 SYMBOL_BLOCK_END = 269;
constexpr quint32 SYMBOL_MATCH = 270;

constexpr size_t FAR_DISTANCE = 0x2000;
constexpr size_t FARTHER_DISTANCE = 0x40000;

}

NRar2Decoder::NRar2Decoder(quint64 windowSize)
    : NRarDecoder(windowSize, MAX_MATCH)
{
}

void NRar2Decoder::OnFileStart()
{
    if(!this->hasTables)
    {
        ReadTables();
    }
}

void NRar2Decoder::OnFileEnd()
{
    if(IsDataEnd())
    {
        return;
    }
    this->bits->Fill();
    const bool isBlockEnd = this->isAudio ? this->channels[this->channel].table.Decode(*this->bits) == AUDIO_BLOCK_END : this->codeTable.Decode(*this->bits) == SYMBOL_BLOCK_END;
    if(isBlockEnd)
    {
        ReadTables();
    }
}

void NRar2Decoder::ReadTables()
{
    this->bits->Fill();
    this->isAudio = this->bits->Take(1) != 0;
    const bool isKeeping = this->bits->Take(1) != 0; // the lengths are the difference to the last ones
    if(!isKeeping)
    {
        this->lengths.fill(0);
    }
    size_t total = CODE_SYMBOLS + DISTANCE_SYMBOLS + LENGTH_SYMBOLS;
    if(this->isAudio)
    {
        this->channelCount = this->bits->Take(2) + 1;
        this->channel = this->channel >= this->channelCount ? 0 : this->channel;
        total = AUDIO_SYMBOLS * this->channelCount;
    }

    constexpr size_t SMALL_SYMBOLS = 19;
    std::array<quint8, SMALL_SYMBOLS> smallLengths;
    for(quint8& length : smallLengths)
    {
        length = static_cast<quint8>(this->bits->Read(4));
    }
    NHuffmanTable<SMALL_SYMBOLS, 8, MAX_CODE_BITS> smallTable;
    smallTable.Build(smallLengths.data(), smallLengths.size());

    constexpr quint32 REPEAT = 16;
    constexpr quint32 ZEROS_SHORT = 17;
    size_t index = 0;
    while(index < total)
    {
        this->bits->Fill();
        const quint32 symbol = smallTable.Decode(*this->bits);
        if(symbol < REPEAT)
        {
            this->lengths[index] = (this->lengths[index] + symbol) & 0xF;
            index++;
            continue;
        }
        size_t count = 0;
        quint8 value = 0;
        if(symbol == REPEAT)
        {
            if(index == 0)
            {
                ThrowDamaged();
            }
            count = this->bits->Take(2) + 3;
            value = this->lengths[index - 1];
        }
        else
        {
            count = symbol == ZEROS_SHORT ? this->bits->Take(3) + 3 : this->bits->Take(7) + 11;
        }
        count = std::min(count, total - index);
        std::fill_n(this->lengths.begin() + static_cast<ptrdiff_t>(index), count, value);
        index += count;
    }
    const quint8* next = this->lengths.data();
    if(this->isAudio)
    {
        for(size_t number = 0; number < this->channelCount; number++)
        {
            this->channels[number].table.Build(next, AUDIO_SYMBOLS);
            next += AUDIO_SYMBOLS;
        }
    }
    else
    {
        this->codeTable.Build(next, CODE_SYMBOLS);
        next += CODE_SYMBOLS;
        this->distanceTable.Build(next, DISTANCE_SYMBOLS);
        next += DISTANCE_SYMBOLS;
        this->lengthTable.Build(next, LENGTH_SYMBOLS);
    }
    this->hasTables = true;
}

void NRar2Decoder::DecodeUntil(size_t stopPos)
{
    while(this->writePos < stopPos && !IsDataEnd())
    {
        if(this->isAudio)
        {
            DecodeAudio(stopPos);
        }
        else
        {
            DecodeMatches(stopPos);
        }
    }
}

void NRar2Decoder::DecodeAudio(size_t stopPos)
{
    constexpr quint32 ADAPT_INTERVAL = 32;
    while(this->writePos < stopPos && !IsDataEnd())
    {
        NChannel& current = this->channels[this->channel];
        this->bits->Fill();
        const quint32 symbol = current.table.Decode(*this->bits);
        if(symbol == AUDIO_BLOCK_END)
        {
            ReadTables();
            break;
        }
        NRarAudio<5>& audio = current.audio;
        audio.Shift();
        const std::array<int, 5> inputs{ audio.history[0], audio.history[1], audio.history[2], audio.history[3], this->otherDelta };
        this->window[this->writePos++] = audio.Decode(static_cast<quint8>(symbol), inputs);
        this->otherDelta = audio.lastDelta;
        current.count++;
        if(current.count % ADAPT_INTERVAL == 0)
        {
            audio.Adapt();
        }
        this->channel = this->channel + 1 == this->channelCount ? 0 : this->channel + 1;
    }
}

void NRar2Decoder::Copy(size_t distance, size_t length)
{
    this->lastDistances[this->distanceIndex] = distance;
    this->distanceIndex = (this->distanceIndex + 1) % this->lastDistances.size();
    this->lastLength = length;
    CopyMatch(distance, length);
}

void NRar2Decoder::DecodeMatches(size_t stopPos)
{
    const auto readNumber = [this](const NRarRange& range)
    {
        const size_t value = range.base + (range.extraBits > 0 ? this->bits->Take(range.extraBits) : 0);
        return value;
    };
    while(this->writePos < stopPos && !IsDataEnd())
    {
        this->bits->Fill();
        const quint32 symbol = this->codeTable.Decode(*this->bits);
        if(symbol < BYTE_VALUES)
        {
            this->window[this->writePos++] = static_cast<quint8>(symbol);
        }
        else if(symbol >= SYMBOL_MATCH)
        {
            size_t length = readNumber(NRarTables::LENGTHS[symbol - SYMBOL_MATCH]) + 3;
            const NRarRange range = NRarTables::DISTANCES[this->distanceTable.Decode(*this->bits)];
            this->bits->Fill();
            const size_t distance = readNumber(range) + 1;
            length += (distance >= FAR_DISTANCE ? 1 : 0) + (distance >= FARTHER_DISTANCE ? 1 : 0);
            Copy(distance, length);
        }
        else if(symbol == SYMBOL_BLOCK_END)
        {
            ReadTables();
            break;
        }
        else if(symbol == SYMBOL_REPEAT)
        {
            Copy(this->lastDistances[(this->distanceIndex + 3) % this->lastDistances.size()], this->lastLength);
        }
        else if(symbol < SYMBOL_SHORT_MATCH)
        {
            constexpr size_t NEAR_DISTANCE = 0x101;
            const size_t age = symbol - SYMBOL_REPEAT;
            const size_t distance = this->lastDistances[(this->distanceIndex + this->lastDistances.size() - age) % this->lastDistances.size()];
            size_t length = readNumber(NRarTables::LENGTHS[this->lengthTable.Decode(*this->bits)]) + 2;
            length += (distance >= NEAR_DISTANCE ? 1 : 0) + (distance >= FAR_DISTANCE ? 1 : 0) + (distance >= FARTHER_DISTANCE ? 1 : 0);
            Copy(distance, length);
        }
        else
        {
            const size_t distance = readNumber(NRarTables::SHORT_DISTANCES[symbol - SYMBOL_SHORT_MATCH]) + 1;
            Copy(distance, 2);
        }
    }
}

}
