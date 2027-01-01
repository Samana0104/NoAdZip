#include "NBandSound.h"

#include "NArchiveError.h"
#include "NBandTables.h"

namespace NoAdZip
{

namespace
{

constexpr float LOWEST_LEVEL = 64;
constexpr int NOISE_ZERO = 6;
constexpr int MAX_LEVEL = 127;
constexpr int MAX_NOISE = 30;
constexpr int COARSE_STEPS = 1; // for twice the loudness
constexpr int FINE_STEPS = 2;
constexpr int BALANCE_MIDDLE = 12; // in coarse steps

// Reads the difference that stands for a symbol.
[[nodiscard]] int ReadChange(NBitSpan& bits, const NBandTables::NBook& book)
{
    const quint32 symbol = book.code.Read(bits);
    if(symbol == NPrefixCode::NO_SYMBOL)
    {
        ThrowDamaged();
    }
    return static_cast<int>(symbol) + book.lowest;
}

void CheckNumber(int number, int highest)
{
    if(number < 0 || number > highest)
    {
        ThrowDamaged();
    }
}

}

void NBandSound::NGrid::Read(NBitSpan& bits)
{
    *this = {};
    constexpr quint32 EARLY = 2; // flags of the kind: the start, or the end, is not at the border of the packet
    constexpr quint32 LATE = 1;
    const quint32 kind = bits.Read(2);
    if(kind == 0)
    {
        this->count = size_t{ 1 } << bits.Read(2);
        if(this->count > MAX_SPANS)
        {
            ThrowDamaged();
        }
        const size_t width = (TIME_COUNT + this->count / 2) / this->count;
        for(size_t index = 0; index < this->count; index++)
        {
            this->borders[index] = index * width;
        }
        this->borders[this->count] = TIME_COUNT;
        this->isFine.fill(bits.ReadFlag());
    }
    else
    {
        const bool isEarly = (kind & EARLY) != 0;
        const bool isLate = (kind & LATE) != 0;
        const size_t start = isEarly ? bits.Read(2) : 0;
        const size_t end = TIME_COUNT + (isLate ? bits.Read(2) : 0);
        const size_t startCount = isEarly ? bits.Read(2) : 0;
        const size_t endCount = isLate ? bits.Read(2) : 0;
        this->count = startCount + endCount + 1;
        if(this->count > MAX_SPANS)
        {
            ThrowDamaged();
        }
        const auto readWidth = [&bits]
        {
            return size_t{ bits.Read(2) } * 2 + 2;
        };
        this->borders[0] = start;
        this->borders[this->count] = end;
        for(size_t index = 0; index < startCount; index++)
        {
            this->borders[index + 1] = this->borders[index] + readWidth();
        }
        for(size_t index = this->count; index > startCount + 1; index--)
        {
            const size_t width = readWidth();
            this->borders[index - 1] = this->borders[index] - std::min(width, this->borders[index]);
        }
        const size_t pointer = bits.Read(static_cast<unsigned>(std::bit_width(this->count)));
        if(pointer > this->count + 1)
        {
            ThrowDamaged();
        }
        for(size_t index = 0; index < this->count; index++)
        {
            this->isFine[isEarly ? index : this->count - 1 - index] = bits.ReadFlag();
        }
        if(isLate)
        {
            this->hit = pointer > 0 ? std::optional(this->count + 1 - pointer) : std::nullopt;
        }
        else
        {
            this->hit = pointer > 1 ? std::optional(pointer - 1) : std::nullopt;
        }
        for(size_t index = 0; index < this->count; index++)
        {
            if(this->borders[index] >= this->borders[index + 1])
            {
                ThrowDamaged();
            }
        }
        // The noise changes where the loud sound starts.
        this->noiseBorders[1] = pointer > 1 ? *this->hit : isLate || pointer == 1 ? this->count - 1
                                                                                  : 1;
    }
    this->noiseCount = this->count > 1 ? 2 : 1;
    const size_t middle = kind == 0 ? this->count / 2 : this->noiseBorders[1];
    this->noiseBorders[0] = this->borders[0];
    this->noiseBorders[1] = this->borders[middle];
    this->noiseBorders[this->noiseCount] = this->borders[this->count];
}

void NBandSound::StartPacket()
{
    if(this->grid.count > 0)
    {
        this->lastLevels = this->levelNumbers[this->grid.count - 1];
        this->wasFine = this->grid.isFine[this->grid.count - 1];
        this->lastNoise = this->noiseNumbers[this->grid.noiseCount - 1];
    }
}

void NBandSound::ReadDirections(NBitSpan& bits)
{
    for(size_t span = 0; span < this->grid.count; span++)
    {
        this->isTime[span] = bits.ReadFlag();
    }
    for(size_t span = 0; span < this->grid.noiseCount; span++)
    {
        this->isNoiseTime[span] = bits.ReadFlag();
    }
}

void NBandSound::ReadFlatness(NBitSpan& bits, const NBandLayout& layout)
{
    for(size_t part = 0; part + 1 < layout.noise.size(); part++)
    {
        this->flatness[part] = static_cast<NFlatness>(bits.Read(2));
    }
}

void NBandSound::ReadLevels(NBitSpan& bits, const NBandLayout& layout, bool isCoarse, bool isBalance)
{
    const unsigned firstBits = 7U - (isCoarse ? 1 : 0) - (isBalance ? 1 : 0);
    const int step = isBalance ? 2 : 1;
    const auto kind = static_cast<NBandTables::NKind>((isCoarse ? NBandTables::COARSE_LEVEL : NBandTables::LEVEL) + (isBalance ? 1 : 0));
    for(size_t span = 0; span < this->grid.count; span++)
    {
        const std::vector<size_t>& parts = layout.GetParts(this->grid.isFine[span]);
        const size_t count = parts.size() - 1;
        NBandValues<int>& numbers = this->levelNumbers[span];
        const NBandTables::NBook& book = NBandTables::GetBook(kind, this->isTime[span]);
        if(this->isTime[span])
        {
            const NBandValues<int>& last = span > 0 ? this->levelNumbers[span - 1] : this->lastLevels;
            const bool wasLastFine = span > 0 ? this->grid.isFine[span - 1] : this->wasFine;
            const std::vector<size_t>& lastParts = layout.GetParts(wasLastFine);
            size_t place = 0;
            for(size_t part = 0; part < count; part++)
            {
                // The part that the lowest band of this one was in
                while(place + 2 < lastParts.size() && lastParts[place + 1] <= parts[part])
                {
                    place++;
                }
                numbers[part] = last[place] + ReadChange(bits, book) * step;
            }
        }
        else
        {
            numbers[0] = static_cast<int>(bits.Read(firstBits)) * step;
            for(size_t part = 1; part < count; part++)
            {
                numbers[part] = numbers[part - 1] + ReadChange(bits, book) * step;
            }
        }
        for(size_t part = 0; part < count; part++)
        {
            CheckNumber(numbers[part], MAX_LEVEL);
        }
    }
}

void NBandSound::ReadNoise(NBitSpan& bits, const NBandLayout& layout, bool isBalance)
{
    constexpr unsigned FIRST_BITS = 5;
    const int step = isBalance ? 2 : 1;
    const size_t count = layout.noise.size() - 1;
    for(size_t span = 0; span < this->grid.noiseCount; span++)
    {
        NNoiseValues& numbers = this->noiseNumbers[span];
        const NBandTables::NBook& book = NBandTables::GetBook(isBalance ? NBandTables::NOISE_BALANCE : NBandTables::NOISE, this->isNoiseTime[span]);
        const NNoiseValues& last = span > 0 ? this->noiseNumbers[span - 1] : this->lastNoise;
        for(size_t part = 0; part < count; part++)
        {
            if(this->isNoiseTime[span])
            {
                numbers[part] = last[part] + ReadChange(bits, book) * step;
            }
            else
            {
                numbers[part] = part == 0 ? static_cast<int>(bits.Read(FIRST_BITS)) * step : numbers[part - 1] + ReadChange(bits, book) * step;
            }
            CheckNumber(numbers[part], MAX_NOISE);
        }
    }
}

void NBandSound::ReadTones(NBitSpan& bits, const NBandLayout& layout)
{
    this->hasTone.fill(false);
    const bool hasTones = bits.ReadFlag();
    for(size_t part = 0; part + 1 < layout.fine.size() && hasTones; part++)
    {
        this->hasTone[part] = bits.ReadFlag();
    }
}

void NBandSound::SetValues(bool isCoarse)
{
    const float steps = isCoarse ? COARSE_STEPS : FINE_STEPS;
    for(size_t span = 0; span < this->grid.count; span++)
    {
        std::ranges::transform(this->levelNumbers[span], this->levels[span].begin(), [steps](int number)
                               {
                                   return LOWEST_LEVEL * std::exp2(static_cast<float>(number) / steps);
                               });
    }
    for(size_t span = 0; span < this->grid.noiseCount; span++)
    {
        std::ranges::transform(this->noiseNumbers[span], this->noise[span].begin(), [](int number)
                               {
                                   return std::exp2(static_cast<float>(NOISE_ZERO - number));
                               });
    }
}

void NBandSound::SetValues(NBandSound& left, NBandSound& right, bool isCoarse)
{
    const int steps = isCoarse ? COARSE_STEPS : FINE_STEPS;
    const auto share = [](float both, int balance, int middle, int stepCount, float& leftValue, float& rightValue)
    {
        const float ratio = std::exp2(static_cast<float>(middle - balance) / static_cast<float>(stepCount));
        leftValue = both * 2 / (1 + ratio);
        rightValue = both * 2 / (1 + 1 / ratio);
    };
    left.SetValues(isCoarse);
    for(size_t span = 0; span < left.grid.count; span++)
    {
        for(size_t part = 0; part < NBandLayout::MAX_COUNT; part++)
        {
            float& level = left.levels[span][part];
            share(level, right.levelNumbers[span][part], BALANCE_MIDDLE * steps, steps, level, right.levels[span][part]);
        }
    }
    for(size_t span = 0; span < left.grid.noiseCount; span++)
    {
        for(size_t part = 0; part < NBandLayout::MAX_NOISE_PARTS; part++)
        {
            float& level = left.noise[span][part];
            share(level, right.noiseNumbers[span][part], BALANCE_MIDDLE, COARSE_STEPS, level, right.noise[span][part]);
        }
    }
}

}
