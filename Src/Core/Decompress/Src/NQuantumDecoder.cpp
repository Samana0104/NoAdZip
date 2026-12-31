// Quantum follows libmspack, copyright (C) 2003-2023 Stuart Caie, based on an implementation by Matthew Russotto.
// So this file is under the GNU LGPL version 2.1 (Licenses/LGPL-2.1.txt), unlike the rest of NoAdZip.
// Rewritten in C++ and changed for NoAdZip in 2026.
#include "NQuantumDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr size_t FRAME_SIZE = 32768;
constexpr size_t MAX_MATCH = 259;
constexpr size_t LITERALS_PER_MODEL = 64;
constexpr quint32 SELECTOR_COUNT = 7;
constexpr quint32 LONG_MATCH = 6;
constexpr quint32 MIN_MATCH = 3;
constexpr quint32 MIN_LONG_MATCH = 5;
constexpr size_t LENGTH_COUNT = 27;
constexpr std::array<quint8, LENGTH_COUNT> LENGTH_BASES{ 0, 1, 2, 3, 4, 5, 6, 8, 10, 12, 14, 18, 22, 26, 30, 38, 46, 54, 62, 78, 94, 110, 126, 158, 190, 222, 254 };
constexpr std::array<quint8, LENGTH_COUNT> LENGTH_BITS{ 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };

}

void NQuantumDecoder::NModel::Init(quint32 first, size_t count)
{
    constexpr int FIRST_UPDATES = 4;
    this->size = count;
    this->updatesLeft = FIRST_UPDATES;
    for(size_t index = 0; index <= count; index++)
    {
        this->symbols[index] = { static_cast<quint16>(first + index), static_cast<quint16>(count - index) };
    }
}

void NQuantumDecoder::NModel::Update()
{
    constexpr int UPDATES_PER_SORT = 50;
    this->updatesLeft--;
    if(this->updatesLeft > 0)
    {
        for(size_t index = this->size; index-- > 0;)
        {
            const int next = this->symbols[index + 1].total;
            this->symbols[index].total = static_cast<quint16>(std::max(this->symbols[index].total >> 1, next + 1));
        }
        return;
    }
    this->updatesLeft = UPDATES_PER_SORT;
    for(size_t index = 0; index < this->size; index++)
    {
        const int frequency = this->symbols[index].total - this->symbols[index + 1].total;
        this->symbols[index].total = static_cast<quint16>((frequency + 1) >> 1);
    }
    // The order of equal symbols matters, so it must be this way of sorting.
    for(size_t index = 0; index + 1 < this->size; index++)
    {
        for(size_t other = index + 1; other < this->size; other++)
        {
            if(this->symbols[index].total < this->symbols[other].total)
            {
                std::swap(this->symbols[index], this->symbols[other]);
            }
        }
    }
    for(size_t index = this->size; index-- > 0;)
    {
        this->symbols[index].total = static_cast<quint16>(this->symbols[index].total + this->symbols[index + 1].total);
    }
}

NQuantumDecoder::NQuantumDecoder(NInputPtr input, quint32 windowBits, quint64 size)
    : NWindowDecoder(quint64{ 1 } << std::clamp(windowBits, MIN_WINDOW_BITS, MAX_WINDOW_BITS), MAX_MATCH)
    , input(std::move(input))
    , bits(*this->input)
    , leftSize(size)
{
    if(windowBits < MIN_WINDOW_BITS || windowBits > MAX_WINDOW_BITS)
    {
        ThrowDamaged();
    }
    const size_t slotCount = windowBits * size_t{ 2 };
    this->selector.Init(0, SELECTOR_COUNT);
    for(size_t index = 0; index < this->literals.size(); index++)
    {
        this->literals[index].Init(static_cast<quint32>(index * LITERALS_PER_MODEL), LITERALS_PER_MODEL);
    }
    this->distances[0].Init(0, std::min<size_t>(slotCount, 24));
    this->distances[1].Init(0, std::min<size_t>(slotCount, 36));
    this->distances[2].Init(0, slotCount);
    this->lengths.Init(0, LENGTH_COUNT);
}

quint32 NQuantumDecoder::DecodeSymbol(NModel& model)
{
    constexpr quint16 STEP = 8;
    constexpr quint16 MAX_TOTAL = 3800;
    constexpr quint32 TOP_BIT = 0x8000;
    constexpr quint32 SECOND_BIT = 0x4000;
    constexpr quint32 MASK = 0xFFFF;

    const quint32 total = model.symbols[0].total;
    const quint32 range = ((this->high - this->low) & MASK) + 1;
    const quint32 frequency = ((((this->code - this->low) & MASK) + 1) * total - 1) / range;
    size_t index = 0;
    while(index + 1 < model.size && model.symbols[index + 1].total > frequency)
    {
        index++;
    }
    const quint32 value = model.symbols[index].value;
    this->high = (this->low + model.symbols[index].total * range / total - 1) & MASK;
    this->low = (this->low + model.symbols[index + 1].total * range / total) & MASK;
    for(size_t other = 0; other <= index; other++)
    {
        model.symbols[other].total = static_cast<quint16>(model.symbols[other].total + STEP);
    }
    if(model.symbols[0].total > MAX_TOTAL)
    {
        model.Update();
    }

    this->bits.Fill();
    for(unsigned count = 0; count < NMsbBitReader::MIN_BITS; count++)
    {
        if(((this->low ^ this->high) & TOP_BIT) != 0)
        {
            if((this->low & SECOND_BIT) == 0 || (this->high & SECOND_BIT) != 0)
            {
                break;
            }
            this->code ^= SECOND_BIT;
            this->low &= SECOND_BIT - 1;
            this->high |= SECOND_BIT;
        }
        this->low = (this->low << 1) & MASK;
        this->high = ((this->high << 1) | 1) & MASK;
        this->code = ((this->code << 1) | this->bits.Take(1)) & MASK;
    }
    return value;
}

size_t NQuantumDecoder::ReadDistance(NModel& model)
{
    const quint32 slot = DecodeSymbol(model);
    const quint32 extraBits = slot < 2 ? 0 : (slot >> 1) - 1;
    const quint32 base = slot < 2 ? slot : (2 | (slot & 1)) << extraBits;
    const size_t distance = size_t{ base } + this->bits.Read(extraBits) + 1;
    return distance;
}

void NQuantumDecoder::StartFrame()
{
    constexpr unsigned CODE_BITS = 16;
    if(this->isStarted)
    {
        this->bits.AlignToByte();
        while(this->input->ReadU8() != FRAME_END)
        {
        }
    }
    this->isStarted = true;
    this->high = 0xFFFF;
    this->low = 0;
    this->code = this->bits.Read(CODE_BITS);
    this->frameLeft = static_cast<size_t>(std::min<quint64>(FRAME_SIZE, this->leftSize));
    this->leftSize -= this->frameLeft;
}

void NQuantumDecoder::Decode()
{
    while(this->writePos < this->writeLimit)
    {
        if(this->frameLeft == 0)
        {
            if(this->leftSize == 0)
            {
                this->bits.CheckEnd();
                this->isFinished = true;
                break;
            }
            StartFrame();
        }
        const quint32 kind = DecodeSymbol(this->selector);
        if(kind < this->literals.size())
        {
            this->window[this->writePos++] = static_cast<quint8>(DecodeSymbol(this->literals[kind]));
            this->frameLeft--;
            continue;
        }
        size_t length = kind - this->literals.size() + MIN_MATCH;
        if(kind == LONG_MATCH)
        {
            const quint32 slot = DecodeSymbol(this->lengths);
            length = size_t{ LENGTH_BASES[slot] } + this->bits.Read(LENGTH_BITS[slot]) + MIN_LONG_MATCH;
        }
        const size_t distance = ReadDistance(this->distances[kind - this->literals.size()]);
        if(length > this->frameLeft)
        {
            ThrowDamaged();
        }
        CopyMatch(distance, length);
        this->frameLeft -= length;
    }
}

}
