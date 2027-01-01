#include "NCeltBands.h"

#include "NPulseCode.h"

namespace NoAdZip
{

namespace
{

constexpr int FINE = NOpusCoder::FINE;
constexpr float HALF_ROOT = std::numbers::sqrt2_v<float> / 2;
constexpr float ONE = 32768;

// Both sides need exactly the same, so these only use whole numbers.
[[nodiscard]] int Multiply(int first, int second)
{
    return (16384 + static_cast<qint16>(first) * static_cast<qint16>(second)) >> 15;
}

// The logarithm of sine / cosine
[[nodiscard]] int GetSlope(int sine, int cosine)
{
    constexpr int BITS = 15;
    const int cosineBits = std::bit_width(static_cast<quint32>(cosine));
    const int sineBits = std::bit_width(static_cast<quint32>(sine));
    cosine <<= BITS - cosineBits;
    sine <<= BITS - sineBits;
    return (sineBits - cosineBits) * (1 << 11) + Multiply(sine, Multiply(sine, -2597) + 7932) - Multiply(cosine, Multiply(cosine, -2597) + 7932);
}

[[nodiscard]] int GetRoot(quint32 value)
{
    int root = static_cast<int>(std::sqrt(static_cast<double>(value)));
    return root;
}

// How many steps an angle has
[[nodiscard]] int GetSteps(int size, int bits, int offset, int limit, bool isStereo)
{
    static constexpr std::array<int, 8> POWERS{ 16384, 17866, 19483, 21247, 23170, 25267, 27554, 30048 };
    const int freedom = 2 * size - 1 - (isStereo && size == 2 ? 1 : 0);
    const int own = std::min({ (bits + freedom * offset) / freedom, bits - limit - 4 * FINE, 8 * FINE });
    if(own < FINE / 2)
    {
        return 1;
    }
    const int steps = POWERS[static_cast<size_t>(own % FINE)] >> (14 - own / FINE);
    return (steps + 1) / 2 * 2;
}

// Puts the values of each block together, or back into the order of their tones.
// isMixed: the blocks come from a long one, and the ones that are alike should be next to each other.
void Sort(std::span<float> values, size_t blocks, bool isMixed, bool isBack)
{
    static constexpr std::array<size_t, 30> ORDER{ 1, 0, 3, 0, 2, 1, 7, 0, 4, 3, 6, 1, 5, 2, 15, 0, 8, 7, 12, 3, 11, 4, 14, 1, 9, 6, 13, 2, 10, 5 };
    const std::vector<float> old(values.begin(), values.end());
    const size_t size = values.size() / blocks;
    for(size_t block = 0; block < blocks; block++)
    {
        const size_t place = isMixed ? ORDER[blocks - 2 + block] : block;
        for(size_t index = 0; index < size; index++)
        {
            const size_t sorted = place * size + index;
            const size_t mixed = index * blocks + block;
            values[isBack ? mixed : sorted] = old[isBack ? sorted : mixed];
        }
    }
}

// Turns each value a bit into its neighbor and back.
void Turn(std::span<float> values, size_t stride, float cosine, float sine)
{
    const auto turn = [&](size_t index)
    {
        const float first = values[index];
        const float second = values[index + stride];
        values[index + stride] = cosine * second + sine * first;
        values[index] = cosine * first - sine * second;
    };
    for(size_t index = 0; index + stride < values.size(); index++)
    {
        turn(index);
    }
    for(size_t index = values.size() - std::min(values.size(), 2 * stride); index > 0; index--)
    {
        turn(index - 1);
    }
}

// Spreads the pulses over their neighbors, so that few of them do not sound like tones. isBack: for the reader
void Spread(std::span<float> values, size_t blocks, int sum, NCeltBands::NSpread spread, bool isBack)
{
    static constexpr std::array<float, 4> FACTORS{ 0, 15, 10, 5 };
    if(2 * static_cast<size_t>(sum) >= values.size() || spread == NCeltBands::NSpread::NONE)
    {
        return;
    }
    const float size = static_cast<float>(values.size());
    const float gain = size / (size + FACTORS[static_cast<size_t>(spread)] * static_cast<float>(sum));
    const float angle = gain * gain / 2 * (std::numbers::pi_v<float> / 2);
    const float cosine = std::cos(angle);
    const float sine = std::sin(angle);
    size_t stride = 0;
    if(values.size() >= 8 * blocks)
    {
        stride = 1;
        while((stride * stride + stride) * blocks + blocks / 4 < values.size())
        {
            stride++;
        }
    }
    const size_t blockSize = values.size() / blocks;
    for(size_t block = 0; block < blocks; block++)
    {
        const std::span<float> part = values.subspan(block * blockSize, blockSize);
        if(isBack && stride > 0)
        {
            Turn(part, stride, sine, cosine);
        }
        Turn(part, 1, cosine, isBack ? sine : -sine);
        if(!isBack && stride > 0)
        {
            Turn(part, stride, sine, -cosine);
        }
    }
}

// Puts two channels back together that were stored as their middle and their difference.
void Merge(std::span<float> left, std::span<float> right, float middle)
{
    constexpr float NOTHING = 6e-4F;
    const float product = middle * std::inner_product(left.begin(), left.end(), right.begin(), 0.0F);
    const float side = std::inner_product(right.begin(), right.end(), right.begin(), 0.0F);
    const float leftSize = middle * middle + side - 2 * product;
    const float rightSize = middle * middle + side + 2 * product;
    if(leftSize < NOTHING || rightSize < NOTHING)
    {
        std::ranges::copy(left, right.begin());
        return;
    }
    const float leftGain = 1 / std::sqrt(leftSize);
    const float rightGain = 1 / std::sqrt(rightSize);
    for(size_t index = 0; index < left.size(); index++)
    {
        const float one = middle * left[index];
        const float other = right[index];
        left[index] = leftGain * (one - other);
        right[index] = rightGain * (one + other);
    }
}

[[nodiscard]] quint32 GetFullMask(size_t blocks)
{
    return (1U << blocks) - 1;
}

}

NCeltBands::NCeltBands(NOpusCoder& coder)
    : coder(&coder)
{
}

void NCeltBands::FindPulses([[maybe_unused]] std::span<const float> shape, [[maybe_unused]] int sum, [[maybe_unused]] std::span<int> pulses) const
{
}

int NCeltBands::FindAngle([[maybe_unused]] std::span<const float> first, [[maybe_unused]] std::span<const float> second, [[maybe_unused]] bool isStereo) const
{
    return 0;
}

void NCeltBands::Join([[maybe_unused]] std::span<float> left, [[maybe_unused]] std::span<const float> right, [[maybe_unused]] size_t joinedBand) const
{
}

quint32 NCeltBands::GetNextSeed(quint32 seed)
{
    return seed * 1664525 + 1013904223;
}

int NCeltBands::GetCosine(int angle)
{
    const int square = (4096 + angle * angle) >> 13;
    return 1 + (32767 - square) + Multiply(square, -7651 + Multiply(square, 8277 + Multiply(-626, square)));
}

void NCeltBands::SetSize(std::span<float> values, float size)
{
    constexpr float NOTHING = 1e-15F;
    const float energy = std::inner_product(values.begin(), values.end(), values.begin(), NOTHING);
    const float gain = size / std::sqrt(energy);
    for(float& value : values)
    {
        value *= gain;
    }
}

void NCeltBands::Cross(std::span<float> values, size_t stride)
{
    for(size_t start = 0; start + 2 * stride <= values.size(); start += 2 * stride)
    {
        for(size_t index = start; index < start + stride; index++)
        {
            const float first = HALF_ROOT * values[index];
            const float second = HALF_ROOT * values[index + stride];
            values[index] = first + second;
            values[index + stride] = first - second;
        }
    }
}

int NCeltBands::GetResolution(unsigned sizePower, bool isTransient, bool isOther, bool isChanged)
{
    static constexpr std::array<std::array<int, 8>, 4> TABLE{ { { 0, -1, 0, -1, 0, -1, 0, -1 }, { 0, -1, 0, -2, 1, 0, 1, -1 }, { 0, -2, 0, -3, 2, 0, 1, -1 }, { 0, -2, 0, -3, 3, 0, 1, -1 } } };
    return TABLE[sizePower][(isTransient ? 4 : 0) + (isOther ? 2 : 0) + (isChanged ? 1 : 0)];
}

void NCeltBands::CodeResolutions(NOpusCoder& coder, const NCeltBudget::NFrame& frame, bool isTransient, const std::array<bool, BAND_COUNT>& wanted, bool isOther, NCeltBudget::NValues& resolutions)
{
    constexpr unsigned FIRST_POWER = 4;
    constexpr unsigned POWER = 5;
    unsigned power = isTransient ? FIRST_POWER - 2 : FIRST_POWER;
    int end = static_cast<int>(coder.GetSize() * 8);
    const bool canChoose = frame.sizePower > 0 && coder.GetPosition() + static_cast<int>(power) + 1 <= end;
    end -= canChoose ? 1 : 0;
    std::array<bool, BAND_COUNT> isChanged{};
    bool current = false;
    bool hasChanged = false;
    for(size_t band = frame.start; band < frame.end; band++)
    {
        if(coder.GetPosition() + static_cast<int>(power) <= end)
        {
            const bool isSwitched = coder.CodeFlag(wanted[band] != current, power);
            current = current != isSwitched;
            hasChanged = hasChanged || current;
        }
        isChanged[band] = current;
        power = isTransient ? POWER - 1 : POWER;
    }
    const bool isSame = GetResolution(frame.sizePower, isTransient, false, hasChanged) == GetResolution(frame.sizePower, isTransient, true, hasChanged);
    const bool hasOther = canChoose && !isSame && coder.CodeFlag(isOther, 1);
    for(size_t band = frame.start; band < frame.end; band++)
    {
        resolutions[band] = GetResolution(frame.sizePower, isTransient, hasOther, isChanged[band]);
    }
}

NCeltBands::NMasks NCeltBands::Code(const NFrame& newFrame, const NCeltBudget& budget, std::span<float> left, std::span<float> right, quint32& newSeed)
{
    this->frame = newFrame;
    this->intensity = budget.intensity;
    this->seed = newSeed;
    NMasks masks{};
    bool isDual = budget.isDual;
    const bool isStereo = !right.empty();
    const size_t blocks = this->frame.blockCount;
    const auto getPlace = [this](size_t index)
    {
        return static_cast<size_t>(NCeltBudget::EDGES[index]) << this->frame.sizePower;
    };
    // The bands below, which can fill the holes of a band
    const size_t base = getPlace(this->frame.start);
    std::vector<float> lower(getPlace(BAND_COUNT) - base);
    std::vector<float> lowerRight(isDual ? lower.size() : 0);
    const auto getPart = [base](std::vector<float>& values, size_t start, size_t size)
    {
        return std::span(values).subspan(start - base, size);
    };
    size_t lowerBand = 0;
    bool canMove = true;
    int rest = budget.rest;
    for(this->band = this->frame.start; this->band < this->frame.end; this->band++)
    {
        const size_t index = this->band;
        const size_t start = getPlace(index);
        const size_t size = getPlace(index + 1) - start;
        const bool isLast = index + 1 == this->frame.end;
        const int position = this->coder->GetFinePosition();
        rest -= index > this->frame.start ? position : 0;
        this->left = this->frame.total - position - 1;
        int bits = 0;
        if(index < budget.end)
        {
            constexpr int MAX_BITS = 16383;
            const int share = rest / static_cast<int>(std::min<size_t>(3, budget.end - index));
            bits = std::max(0, std::min({ MAX_BITS, this->left + 1, budget.shapes[index] + share }));
        }

        // The band that this one can copy from starts as far below as it is wide.
        if((start >= base + size || index == this->frame.start + 1) && (canMove || lowerBand == 0))
        {
            lowerBand = index;
        }
        if(index == this->frame.start + 1)
        {
            // The second band can be wider than the first one.
            const size_t first = start - base;
            for(size_t more = first; more < size; more++)
            {
                lower[more] = lower[more + first - size];
                if(isDual)
                {
                    lowerRight[more] = lowerRight[more + first - size];
                }
            }
        }
        std::optional<size_t> source;
        quint32 leftMask = GetFullMask(blocks);
        quint32 rightMask = leftMask;
        if(lowerBand != 0 && (this->frame.spread != NSpread::STRONG || blocks > 1 || this->frame.resolutions[index] < 0))
        {
            source = std::max(getPlace(lowerBand), base + size) - size;
            size_t first = lowerBand - 1;
            while(getPlace(first) > *source)
            {
                first--;
            }
            leftMask = 0;
            rightMask = 0;
            for(size_t used = first; used == first || (used < index && getPlace(used) < *source + size); used++)
            {
                leftMask |= masks[used].front();
                rightMask |= masks[used].back();
            }
        }
        if(isDual && index == this->intensity)
        {
            isDual = false;
            for(size_t place = 0; place < start - base; place++)
            {
                lower[place] = (lower[place] + lowerRight[place]) / 2;
            }
        }
        const std::span<float> values = left.subspan(start, size);
        const std::span<const float> lowerPart = source ? getPart(lower, *source, size) : std::span<float>();
        const std::span<float> out = isLast ? std::span<float>() : getPart(lower, start, size);
        if(isDual)
        {
            const std::span<const float> lowerRightPart = source ? getPart(lowerRight, *source, size) : std::span<float>();
            const std::span<float> rightOut = isLast ? std::span<float>() : getPart(lowerRight, start, size);
            leftMask = CodeBand(values, bits / 2, blocks, lowerPart, out, 1, leftMask);
            rightMask = CodeBand(right.subspan(start, size), bits / 2, blocks, lowerRightPart, rightOut, 1, rightMask);
        }
        else
        {
            const quint32 mask = leftMask | rightMask;
            leftMask = isStereo ? CodePair(values, right.subspan(start, size), bits, blocks, lowerPart, out, mask) : CodeBand(values, bits, blocks, lowerPart, out, 1, mask);
            rightMask = leftMask;
        }
        masks[index] = { static_cast<quint8>(leftMask), static_cast<quint8>(rightMask) };
        rest += budget.shapes[index] + position;
        canMove = bits > static_cast<int>(size) * FINE;
    }
    newSeed = this->seed;
    return masks;
}

quint32 NCeltBands::CodeAngle(int angle, int steps, size_t size, bool hasBlocks, bool isStereo)
{
    const quint32 value = static_cast<quint32>(angle);
    const quint32 half = static_cast<quint32>(steps) / 2;
    if(isStereo && size > 2)
    {
        // Small angles are more likely.
        constexpr quint32 WEIGHT = 3;
        const quint32 edge = WEIGHT * (half + 1);
        const auto getStart = [half, edge](quint32 step)
        {
            return step <= half ? WEIGHT * step : step - 1 - half + edge;
        };
        const quint32 place = this->coder->Find(edge + half, getStart(value));
        const quint32 found = place < edge ? place / WEIGHT : half + 1 + place - edge;
        this->coder->Take(getStart(found), getStart(found + 1), edge + half);
        return found;
    }
    if(hasBlocks || isStereo)
    {
        const quint32 found = this->coder->CodeNumber(value, static_cast<quint32>(steps) + 1);
        return found;
    }
    // The middle is more likely.
    const quint32 total = (half + 1) * (half + 1);
    const quint32 count = static_cast<quint32>(steps);
    const auto getStart = [half, total, count](quint32 step)
    {
        return step <= half ? step * (step + 1) / 2 : total - (count + 1 - step) * (count + 2 - step) / 2;
    };
    const quint32 place = this->coder->Find(total, getStart(value));
    const quint32 found = place < half * (half + 1) / 2 ? static_cast<quint32>(GetRoot(8 * place + 1) - 1) / 2 : (2 * (count + 1) - static_cast<quint32>(GetRoot(8 * (total - place - 1) + 1))) / 2;
    const quint32 places = found <= half ? found + 1 : count + 1 - found;
    this->coder->Take(getStart(found), getStart(found) + places, total);
    return found;
}

NCeltBands::NCut NCeltBands::CodeCut(std::span<float> first, std::span<float> second, int& bits, size_t blocks, size_t allBlocks, int sizePower, bool isStereo, quint32& mask)
{
    constexpr int OFFSET = 4;
    constexpr int SMALL_OFFSET = 16;
    const size_t size = first.size();
    const int limit = NCeltBudget::GetWidthBits(this->band) + sizePower * FINE;
    const int offset = limit / 2 - (isStereo && size == 2 ? SMALL_OFFSET : OFFSET);
    const bool isJoined = isStereo && this->band >= this->intensity;
    const int steps = isJoined ? 1 : GetSteps(static_cast<int>(size), bits, offset, limit, isStereo);
    const int position = this->coder->GetFinePosition();
    const bool isWriting = this->coder->IsWriting();
    NCut cut;
    cut.angle = isWriting ? FindAngle(first, second, isStereo) : 0;
    const auto getDifference = [size](int angle)
    {
        return Multiply(static_cast<int>(size - 1) << 7, GetSlope(GetCosine(FULL_ANGLE - angle), GetCosine(angle)));
    };
    if(steps > 1)
    {
        int step = (cut.angle * steps + FULL_ANGLE / 2) / FULL_ANGLE;
        if(isWriting && !isStereo && allBlocks > 1 && step > 0 && step < steps)
        {
            // Sudden sound should not get noise in front of it, which comes from a half without bits.
            const int difference = getDifference(step * FULL_ANGLE / steps);
            step = difference > bits ? steps : difference < -bits ? 0
                                                                  : step;
        }
        step = static_cast<int>(CodeAngle(step, steps, size, allBlocks > 1, isStereo));
        cut.angle = step * FULL_ANGLE / steps;
        if(isWriting && isStereo && cut.angle == 0)
        {
            Join(first, second, this->band);
        }
        else if(isWriting && isStereo)
        {
            for(size_t index = 0; index < size; index++)
            {
                const float one = HALF_ROOT * first[index];
                const float other = HALF_ROOT * second[index];
                first[index] = one + other;
                second[index] = other - one;
            }
        }
    }
    else if(isStereo)
    {
        cut.isTurned = cut.angle > FULL_ANGLE / 2;
        if(isWriting && cut.isTurned)
        {
            std::ranges::transform(second, second.begin(), std::negate());
        }
        if(isWriting)
        {
            Join(first, second, this->band);
        }
        cut.isTurned = bits > 2 * FINE && this->left > 2 * FINE && this->coder->CodeFlag(cut.isTurned, 2);
        cut.angle = 0;
    }
    else
    {
        cut.angle = 0;
    }
    cut.used = this->coder->GetFinePosition() - position;
    bits -= cut.used;
    if(cut.angle == 0)
    {
        mask &= GetFullMask(blocks);
        cut.first = (ONE - 1) / ONE;
        cut.difference = -FULL_ANGLE;
    }
    else if(cut.angle == FULL_ANGLE)
    {
        mask &= GetFullMask(blocks) << blocks;
        cut.second = (ONE - 1) / ONE;
        cut.difference = FULL_ANGLE;
    }
    else
    {
        cut.first = static_cast<float>(GetCosine(cut.angle)) / ONE;
        cut.second = static_cast<float>(GetCosine(FULL_ANGLE - cut.angle)) / ONE;
        cut.difference = getDifference(cut.angle);
    }
    return cut;
}

quint32 NCeltBands::CodeSingle(std::span<float> left, std::span<float> right, std::span<float> out)
{
    for(const std::span<float> channel : { left, right })
    {
        if(!channel.empty())
        {
            bool isNegative = false;
            if(this->left >= FINE)
            {
                isNegative = this->coder->CodeBits(channel.front() < 0 ? 1 : 0, 1) != 0;
                this->left -= FINE;
            }
            channel.front() = isNegative ? -1.0F : 1.0F;
        }
    }
    if(!out.empty())
    {
        out.front() = left.front();
    }
    return 1;
}

quint32 NCeltBands::CodeShape(std::span<float> values, int sum, size_t blocks, float size)
{
    std::vector<int> pulses(values.size());
    if(this->coder->IsWriting())
    {
        Spread(values, blocks, sum, this->frame.spread, false);
        FindPulses(values, sum, pulses);
    }
    const float squares = NPulseCode::Code(*this->coder, pulses, sum);
    const float gain = size / std::sqrt(squares);
    std::ranges::transform(pulses, values.begin(), [gain](int pulse)
                           {
                               return gain * static_cast<float>(pulse);
                           });
    Spread(values, blocks, sum, this->frame.spread, true);
    if(blocks <= 1)
    {
        return 1;
    }
    quint32 mask = 0;
    const size_t blockSize = values.size() / blocks;
    for(size_t index = 0; index < blockSize * blocks; index++)
    {
        mask |= pulses[index] != 0 ? 1U << (index / blockSize) : 0;
    }
    return mask;
}

quint32 NCeltBands::Fill(std::span<float> values, size_t blocks, std::span<const float> lower, float size, quint32 mask)
{
    const quint32 all = GetFullMask(blocks);
    mask &= all;
    if(mask == 0)
    {
        std::ranges::fill(values, 0.0F);
        return 0;
    }
    for(size_t index = 0; index < values.size(); index++)
    {
        constexpr float NOISE = 1.0F / 256;
        constexpr quint32 SIGN = 0x8000;
        this->seed = GetNextSeed(this->seed);
        values[index] = lower.empty() ? static_cast<float>(static_cast<qint32>(this->seed) >> 20) : lower[index] + ((this->seed & SIGN) != 0 ? NOISE : -NOISE);
    }
    SetSize(values, size);
    return lower.empty() ? all : mask;
}

quint32 NCeltBands::CodePart(std::span<float> values, int bits, size_t blocks, std::span<const float> lower, int sizePower, float size, quint32 mask)
{
    constexpr int SPLIT_LIMIT = 12; // parts of bits above the largest code
    if(sizePower >= 0 && values.size() > 2 && bits > NPulseCode::GetMostBits(values.size()) - 1 + SPLIT_LIMIT)
    {
        const size_t half = values.size() / 2;
        const std::span<float> first = values.first(half);
        const std::span<float> second = values.subspan(half);
        const size_t allBlocks = blocks;
        mask = blocks == 1 ? (mask & 1) | mask << 1 : mask;
        blocks = (blocks + 1) / 2;
        sizePower--;
        const NCut cut = CodeCut(first, second, bits, blocks, allBlocks, sizePower, false, mask);
        int difference = cut.difference;
        if(allBlocks > 1 && cut.angle % FULL_ANGLE != 0)
        {
            // The second half comes later, and the first one hides some of its noise.
            difference = cut.angle > FULL_ANGLE / 2 ? difference - (difference >> (4 - sizePower)) : std::min(0, difference + (static_cast<int>(half) * FINE >> (5 - sizePower)));
        }
        int firstBits = std::max(0, std::min(bits, (bits - difference) / 2));
        int secondBits = bits - firstBits;
        this->left -= cut.used;
        const std::span<const float> firstLower = lower.empty() ? lower : lower.first(half);
        const std::span<const float> secondLower = lower.empty() ? lower : lower.subspan(half);
        const int before = this->left;
        constexpr int SMALL = 3 * FINE;
        const auto codeFirst = [&]
        {
            const quint32 found = CodePart(first, firstBits, blocks, firstLower, sizePower, size * cut.first, mask);
            return found;
        };
        const auto codeSecond = [&]
        {
            const quint32 found = CodePart(second, secondBits, blocks, secondLower, sizePower, size * cut.second, mask >> blocks);
            return found << (allBlocks / 2);
        };
        // What the larger half does not need goes to the other one.
        if(firstBits >= secondBits)
        {
            const quint32 found = codeFirst();
            const int unused = firstBits - (before - this->left);
            secondBits += unused > SMALL && cut.angle != 0 ? unused - SMALL : 0;
            return found | codeSecond();
        }
        const quint32 found = codeSecond();
        const int unused = secondBits - (before - this->left);
        firstBits += unused > SMALL && cut.angle != FULL_ANGLE ? unused - SMALL : 0;
        return found | codeFirst();
    }
    int choice = NPulseCode::FindChoice(values.size(), bits);
    while(choice > 0 && NPulseCode::GetBits(values.size(), choice) > this->left)
    {
        choice--;
    }
    this->left -= NPulseCode::GetBits(values.size(), choice);
    const quint32 found = choice > 0 ? CodeShape(values, NPulseCode::GetSum(choice), blocks, size) : Fill(values, blocks, lower, size, mask);
    return found;
}

quint32 NCeltBands::CodeBand(std::span<float> values, int bits, size_t blocks, std::span<const float> lower, std::span<float> out, float size, quint32 mask)
{
    if(values.size() == 1)
    {
        const quint32 single = CodeSingle(values, {}, out);
        return single;
    }
    const bool isWriting = this->coder->IsWriting();
    const bool isLong = blocks == 1;
    int change = this->frame.resolutions[this->band];
    const size_t joins = static_cast<size_t>(std::max(change, 0));
    std::vector<float> changed(lower.begin(), lower.end());
    for(size_t join = 0; join < joins; join++)
    {
        // Two blocks become one.
        static constexpr std::array<quint8, 16> JOINED{ 0, 1, 1, 1, 2, 3, 3, 3, 2, 3, 3, 3, 2, 3, 3, 3 };
        if(isWriting)
        {
            Cross(values, size_t{ 1 } << join);
        }
        Cross(changed, size_t{ 1 } << join);
        mask = JOINED[mask & 0xF] | static_cast<quint32>(JOINED[mask >> 4 & 0xF]) << 2;
    }
    blocks >>= joins;
    size_t blockSize = values.size() / blocks;
    size_t splits = 0;
    for(; blockSize % 2 == 0 && change < 0; change++, splits++)
    {
        if(isWriting)
        {
            Cross(values, blocks);
        }
        Cross(changed, blocks);
        mask |= mask << blocks;
        blocks *= 2;
        blockSize /= 2;
    }
    const size_t parts = blocks << joins;
    if(blocks > 1)
    {
        if(isWriting)
        {
            Sort(values, parts, isLong, false);
        }
        if(!changed.empty())
        {
            Sort(changed, parts, isLong, false);
        }
    }
    quint32 found = CodePart(values, bits, blocks, changed, static_cast<int>(this->frame.sizePower), size, mask);
    if(blocks > 1)
    {
        Sort(values, parts, isLong, true);
    }
    for(size_t split = 0; split < splits; split++)
    {
        blocks /= 2;
        found |= found >> blocks;
        Cross(values, blocks);
    }
    for(size_t join = 0; join < joins; join++)
    {
        static constexpr std::array<quint8, 16> SPLIT{ 0x00, 0x03, 0x0C, 0x0F, 0x30, 0x33, 0x3C, 0x3F, 0xC0, 0xC3, 0xCC, 0xCF, 0xF0, 0xF3, 0xFC, 0xFF };
        found = SPLIT[found & 0xF];
        Cross(values, size_t{ 1 } << join);
    }
    blocks <<= joins;
    if(!out.empty())
    {
        const float gain = std::sqrt(static_cast<float>(values.size()));
        std::ranges::transform(values, out.begin(), [gain](float value)
                               {
                                   return gain * value;
                               });
    }
    return found & GetFullMask(blocks);
}

quint32 NCeltBands::CodePair(std::span<float> left, std::span<float> right, int bits, size_t blocks, std::span<const float> lower, std::span<float> out, quint32 mask)
{
    const size_t size = left.size();
    if(size == 1)
    {
        const quint32 single = CodeSingle(left, right, out);
        return single;
    }
    const quint32 oldMask = mask;
    const NCut cut = CodeCut(left, right, bits, blocks, blocks, static_cast<int>(this->frame.sizePower), true, mask);
    this->left -= cut.used;
    quint32 found = 0;
    if(size == 2)
    {
        // The smaller part is the larger one, turned by 90 degrees.
        const bool hasBoth = cut.angle % FULL_ANGLE != 0;
        const bool isSecond = cut.angle > FULL_ANGLE / 2;
        const std::span<float> large = isSecond ? right : left;
        const std::span<float> small = isSecond ? left : right;
        bits -= hasBoth ? FINE : 0;
        this->left -= hasBoth ? FINE : 0;
        bool isNegative = false;
        if(hasBoth)
        {
            isNegative = this->coder->CodeBits(large[0] * small[1] - large[1] * small[0] < 0 ? 1 : 0, 1) != 0;
        }
        const float sign = isNegative ? -1.0F : 1.0F;
        found = CodeBand(large, bits, blocks, lower, out, 1, oldMask);
        small[0] = -sign * large[1];
        small[1] = sign * large[0];
        for(size_t index = 0; index < size; index++)
        {
            const float middle = cut.first * left[index];
            const float side = cut.second * right[index];
            left[index] = middle - side;
            right[index] = middle + side;
        }
    }
    else
    {
        constexpr int SMALL = 3 * FINE;
        int middleBits = std::max(0, std::min(bits, (bits - cut.difference) / 2));
        int sideBits = bits - middleBits;
        const int before = this->left;
        if(middleBits >= sideBits)
        {
            found = CodeBand(left, middleBits, blocks, lower, out, 1, mask);
            const int unused = middleBits - (before - this->left);
            sideBits += unused > SMALL && cut.angle != 0 ? unused - SMALL : 0;
            found |= CodeBand(right, sideBits, blocks, {}, {}, cut.second, mask >> blocks);
        }
        else
        {
            found = CodeBand(right, sideBits, blocks, {}, {}, cut.second, mask >> blocks);
            const int unused = sideBits - (before - this->left);
            middleBits += unused > SMALL && cut.angle != FULL_ANGLE ? unused - SMALL : 0;
            found |= CodeBand(left, middleBits, blocks, lower, out, 1, mask);
        }
        Merge(left, right, cut.first);
    }
    if(cut.isTurned)
    {
        std::ranges::transform(right, right.begin(), std::negate());
    }
    return found;
}

}
