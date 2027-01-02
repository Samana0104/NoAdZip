#include "NMqDecoder.h"

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

struct NState
{
    quint16 size;      // of the interval for the less likely bit
    quint8 nextLikely; // the state after a likely bit
    quint8 nextRare;
    bool isSwitch; // the other bit is now more likely
};

constexpr std::array<NState, 47> STATES{ { { 0x5601, 1, 1, true }, { 0x3401, 2, 6, false }, { 0x1801, 3, 9, false }, { 0x0AC1, 4, 12, false }, { 0x0521, 5, 29, false }, { 0x0221, 38, 33, false }, { 0x5601, 7, 6, true }, { 0x5401, 8, 14, false }, { 0x4801, 9, 14, false }, { 0x3801, 10, 14, false }, { 0x3001, 11, 17, false }, { 0x2401, 12, 18, false }, { 0x1C01, 13, 20, false }, { 0x1601, 29, 21, false }, { 0x5601, 15, 14, true }, { 0x5401, 16, 14, false }, { 0x5101, 17, 15, false }, { 0x4801, 18, 16, false }, { 0x3801, 19, 17, false }, { 0x3401, 20, 18, false }, { 0x3001, 21, 19, false }, { 0x2801, 22, 19, false }, { 0x2401, 23, 20, false }, { 0x2201, 24, 21, false }, { 0x1C01, 25, 22, false }, { 0x1801, 26, 23, false }, { 0x1601, 27, 24, false }, { 0x1401, 28, 25, false }, { 0x1201, 29, 26, false }, { 0x1101, 30, 27, false }, { 0x0AC1, 31, 28, false }, { 0x09C1, 32, 29, false }, { 0x08A1, 33, 30, false }, { 0x0521, 34, 31, false }, { 0x0441, 35, 32, false }, { 0x02A1, 36, 33, false }, { 0x0221, 37, 34, false }, { 0x0141, 38, 35, false }, { 0x0111, 39, 36, false }, { 0x0085, 40, 37, false }, { 0x0049, 41, 38, false }, { 0x0025, 42, 39, false }, { 0x0015, 43, 40, false }, { 0x0009, 44, 41, false }, { 0x0005, 45, 42, false }, { 0x0001, 45, 43, false }, { 0x5601, 46, 46, false } } };

constexpr quint32 HALF = 0x8000;
constexpr unsigned CODE_SHIFT = 16;

}

NMqDecoder::NMqDecoder(std::span<const quint8> data)
    : data(data)
{
    constexpr unsigned FIRST_SHIFT = 7;
    this->code = static_cast<quint32>(data.empty() ? 0xFF : data[0]) << CODE_SHIFT;
    ReadByte();
    this->code <<= FIRST_SHIFT;
    this->left -= FIRST_SHIFT;
    this->interval = HALF;
}

void NMqDecoder::ReadByte()
{
    constexpr quint8 FULL = 0xFF;
    constexpr quint8 LAST_STUFFED = 0x8F; // larger bytes after FF are the end mark
    constexpr size_t MAX_OVERRUN = 1 << 20;
    const quint8 current = this->pos < this->data.size() ? this->data[this->pos] : FULL;
    const quint8 next = this->pos + 1 < this->data.size() ? this->data[this->pos + 1] : FULL;
    if(current == FULL && next > LAST_STUFFED)
    {
        this->code += 0xFF00;
        this->left = 8;
        this->overrun++;
        if(this->overrun > MAX_OVERRUN)
        {
            ThrowDamaged();
        }
        return;
    }
    this->pos++;
    const bool isStuffed = current == FULL;
    this->code += static_cast<quint32>(next) << (isStuffed ? 9 : 8);
    this->left = isStuffed ? 7 : 8;
}

void NMqDecoder::Shift()
{
    do
    {
        if(this->left == 0)
        {
            ReadByte();
        }
        this->interval <<= 1;
        this->code <<= 1;
        this->left--;
    } while((this->interval & HALF) == 0);
}

quint8 NMqDecoder::Decode(NContext& context)
{
    const NState& state = STATES[context.state];
    const quint32 size = state.size;
    this->interval -= size;
    const bool isLow = this->code >> CODE_SHIFT < size;
    if(!isLow)
    {
        this->code -= size << CODE_SHIFT;
        if((this->interval & HALF) != 0)
        {
            return context.likely;
        }
    }
    const bool isLikely = isLow == (this->interval < size);
    const quint8 bit = isLikely ? context.likely : static_cast<quint8>(1 - context.likely);
    this->interval = isLow ? size : this->interval;
    if(!isLikely && state.isSwitch)
    {
        context.likely = static_cast<quint8>(1 - context.likely);
    }
    context.state = isLikely ? state.nextLikely : state.nextRare;
    Shift();
    return bit;
}

std::optional<qint64> NMqNumbers::Decode(NMqDecoder& decoder)
{
    struct NRange
    {
        unsigned bits;
        qint64 first;
    };
    static constexpr std::array<NRange, 6> RANGES{ { { 2, 0 }, { 4, 4 }, { 6, 20 }, { 8, 84 }, { 12, 340 }, { 32, 4436 } } };
    constexpr size_t LIMIT = 256;
    size_t previous = 1;
    const auto readBit = [this, &decoder, &previous]
    {
        const quint8 bit = decoder.Decode(this->contexts[previous]);
        const size_t next = previous << 1 | bit;
        previous = previous < LIMIT ? next : (next & (2 * LIMIT - 1)) | LIMIT;
        return bit;
    };
    const bool isNegative = readBit() != 0;
    size_t range = 0;
    while(range + 1 < RANGES.size() && readBit() != 0)
    {
        range++;
    }
    qint64 value = 0;
    for(unsigned bit = 0; bit < RANGES[range].bits; bit++)
    {
        value = value << 1 | readBit();
    }
    value += RANGES[range].first;
    const bool isEnd = isNegative && value == 0;
    return isEnd ? std::nullopt : std::optional(isNegative ? -value : value);
}

}
