#include "NCeltBudget.h"

namespace NoAdZip
{

namespace
{

constexpr int FINE = NOpusCoder::FINE;
constexpr size_t BAND_COUNT = NCeltBudget::BAND_COUNT;
using NValues = NCeltBudget::NValues;

// Parts of a bit for a number from 0 up to this
constexpr std::array<int, 24> NUMBER_BITS{ 0, 8, 13, 16, 19, 21, 23, 24, 26, 27, 28, 29, 30, 31, 32, 32, 33, 34, 34, 35, 36, 36, 37, 37 };

// What the bands get for some sizes of packets, in 32nds of a bit for each value
constexpr std::array<std::array<quint8, BAND_COUNT>, 11> PLANS{ {
    { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
    { 90, 80, 75, 69, 63, 56, 49, 40, 34, 29, 20, 18, 10, 0, 0, 0, 0, 0, 0, 0, 0 },
    { 110, 100, 90, 84, 78, 71, 65, 58, 51, 45, 39, 32, 26, 20, 12, 0, 0, 0, 0, 0, 0 },
    { 118, 110, 103, 93, 86, 80, 75, 70, 65, 59, 53, 47, 40, 31, 23, 15, 4, 0, 0, 0, 0 },
    { 126, 119, 112, 104, 95, 89, 83, 78, 72, 66, 60, 54, 47, 39, 32, 25, 17, 12, 1, 0, 0 },
    { 134, 127, 120, 114, 103, 97, 91, 85, 78, 72, 66, 60, 54, 47, 41, 35, 29, 23, 16, 10, 1 },
    { 144, 137, 130, 124, 113, 107, 101, 95, 88, 82, 76, 70, 64, 57, 51, 45, 39, 33, 26, 15, 1 },
    { 152, 145, 138, 132, 123, 117, 111, 105, 98, 92, 86, 80, 74, 67, 61, 55, 49, 43, 36, 20, 1 },
    { 162, 155, 148, 142, 133, 127, 121, 115, 108, 102, 96, 90, 84, 77, 71, 65, 59, 53, 46, 30, 1 },
    { 172, 165, 158, 152, 143, 137, 131, 125, 118, 112, 106, 100, 94, 87, 81, 75, 69, 63, 56, 45, 20 },
    { 200, 200, 200, 200, 200, 200, 200, 200, 198, 193, 188, 183, 178, 173, 168, 163, 158, 153, 148, 129, 104 },
} };

// The most that a band can use, for each size of the blocks with one and with two channels
constexpr std::array<std::array<quint8, BAND_COUNT>, 8> LIMITS{ {
    { 224, 224, 224, 224, 224, 224, 224, 224, 160, 160, 160, 160, 185, 185, 185, 178, 178, 168, 134, 61, 37 },
    { 224, 224, 224, 224, 224, 224, 224, 224, 240, 240, 240, 240, 207, 207, 207, 198, 198, 183, 144, 66, 40 },
    { 160, 160, 160, 160, 160, 160, 160, 160, 185, 185, 185, 185, 193, 193, 193, 183, 183, 172, 138, 64, 38 },
    { 240, 240, 240, 240, 240, 240, 240, 240, 207, 207, 207, 207, 204, 204, 204, 193, 193, 180, 143, 66, 40 },
    { 185, 185, 185, 185, 185, 185, 185, 185, 193, 193, 193, 193, 193, 193, 193, 183, 183, 172, 138, 65, 39 },
    { 207, 207, 207, 207, 207, 207, 207, 207, 204, 204, 204, 204, 201, 201, 201, 188, 188, 176, 141, 66, 40 },
    { 193, 193, 193, 193, 193, 193, 193, 193, 193, 193, 193, 193, 194, 194, 194, 184, 184, 173, 139, 65, 39 },
    { 204, 204, 204, 204, 204, 204, 204, 204, 201, 201, 201, 201, 198, 198, 198, 187, 187, 175, 140, 66, 40 },
} };

// What a band gets from a plan, or its limit behind the last plan. Without the boost
[[nodiscard]] int GetPlan(size_t plan, size_t band, const NCeltBudget::NFrame& frame, const NValues& limits, int slope)
{
    constexpr int MIDDLE = 5;
    const int width = NCeltBudget::GetWidth(band, 0);
    const int bits = plan < PLANS.size() ? frame.channels * width * PLANS[plan][band] << frame.sizePower >> 2 : limits[band];
    if(bits == 0)
    {
        return 0;
    }
    const int bandsAbove = static_cast<int>(frame.end - band) - 1;
    int tilt = frame.channels * width * (slope - MIDDLE - static_cast<int>(frame.sizePower)) * bandsAbove * (FINE << frame.sizePower) >> 6;
    tilt -= width << frame.sizePower == 1 ? frame.channels * FINE : 0;
    return std::max(0, bits + tilt);
}

// Bands that get too little get nothing but one bit for each channel, unless a higher band has enough. Returns what all of them use.
int Cut(const NCeltBudget::NFrame& frame, const NValues& least, const NValues& limits, NValues& bits)
{
    const int floor = frame.channels * FINE;
    bool isUsed = false;
    int sum = 0;
    for(size_t band = frame.end; band > frame.start; band--)
    {
        int& own = bits[band - 1];
        isUsed = isUsed || own >= least[band - 1];
        own = isUsed ? std::min(own, limits[band - 1]) : own >= floor ? floor
                                                                      : 0;
        sum += own;
    }
    return sum;
}

}

int NCeltBudget::GetWidth(size_t band, unsigned sizePower)
{
    return (EDGES[band + 1] - EDGES[band]) << sizePower;
}

int NCeltBudget::GetWidthBits(size_t band)
{
    static constexpr std::array<int, BAND_COUNT> BITS{ 0, 0, 0, 0, 0, 0, 0, 0, 8, 8, 8, 8, 16, 16, 16, 21, 21, 24, 29, 34, 36 };
    return BITS[band];
}

NCeltBudget::NValues NCeltBudget::GetLimits(const NFrame& frame)
{
    constexpr int BASE = 64;
    NValues limits{};
    for(size_t band = 0; band < BAND_COUNT; band++)
    {
        const int limit = LIMITS[2 * frame.sizePower + static_cast<size_t>(frame.channels) - 1][band];
        limits[band] = (limit + BASE) * frame.channels * GetWidth(band, frame.sizePower) >> 2;
    }
    return limits;
}

NCeltBudget::NValues NCeltBudget::CodeBoosts(NOpusCoder& coder, const NFrame& frame, const NValues& limits, const NValues& wanted, int& total)
{
    constexpr int FIRST_POWER = 6; // the chance of the first step
    constexpr int LAST_POWER = 2;
    NValues boosts{};
    int firstPower = FIRST_POWER;
    for(size_t band = frame.start; band < frame.end; band++)
    {
        const int width = frame.channels * GetWidth(band, frame.sizePower);
        const int step = std::min(width * FINE, std::max(FIRST_POWER * FINE, width));
        int& boost = boosts[band];
        int power = firstPower;
        for(int count = 0; coder.GetFinePosition() + power * FINE < total && boost < limits[band]; count++)
        {
            if(!coder.CodeFlag(count < wanted[band], static_cast<unsigned>(power)))
            {
                break;
            }
            boost += step;
            total -= step;
            power = 1;
        }
        firstPower = boost > 0 ? std::max(LAST_POWER, firstPower - 1) : firstPower;
    }
    return boosts;
}

NCeltBudget NCeltBudget::Code(NOpusCoder& coder, const NFrame& frame, const NValues& limits, const NValues& boosts, int slope, int total, const NWish& wish)
{
    constexpr int STEPS = 64; // between two plans
    total = std::max(total, 0);
    NReserve reserve;
    reserve.end = total >= FINE ? FINE : 0;
    total -= reserve.end;
    if(frame.channels == 2)
    {
        const int needed = NUMBER_BITS[frame.end - frame.start];
        reserve.intensity = needed > total ? 0 : needed;
        total -= reserve.intensity;
        reserve.dual = reserve.intensity > 0 && total >= FINE ? FINE : 0;
        total -= reserve.dual;
    }
    NValues least{};
    size_t lastBoost = frame.start;
    for(size_t band = frame.start; band < frame.end; band++)
    {
        least[band] = std::max(frame.channels * FINE, 3 * GetWidth(band, frame.sizePower) * FINE >> 4);
        lastBoost = boosts[band] > 0 ? band : lastBoost;
    }

    // The largest plan that fits, and the one above it
    size_t low = 1;
    size_t high = PLANS.size() - 1;
    while(low <= high)
    {
        const size_t middle = (low + high) / 2;
        NValues bits{};
        for(size_t band = frame.start; band < frame.end; band++)
        {
            bits[band] = GetPlan(middle, band, frame, limits, slope) + boosts[band];
        }
        if(Cut(frame, least, limits, bits) > total)
        {
            high = middle - 1;
        }
        else
        {
            low = middle + 1;
        }
    }
    high = low--;
    NValues bits{};
    NValues more{};
    for(size_t band = frame.start; band < frame.end; band++)
    {
        bits[band] = GetPlan(low, band, frame, limits, slope) + (low > 0 ? boosts[band] : 0);
        more[band] = std::max(0, GetPlan(high, band, frame, limits, slope) + boosts[band] - bits[band]);
    }
    // The largest step between both that fits
    int lowStep = 0;
    int highStep = STEPS;
    NCeltBudget budget;
    const auto mix = [&](int step)
    {
        NValues mixed{};
        for(size_t band = frame.start; band < frame.end; band++)
        {
            mixed[band] = bits[band] + step * more[band] / STEPS;
        }
        return mixed;
    };
    while(highStep - lowStep > 1)
    {
        const int middle = (lowStep + highStep) / 2;
        NValues mixed = mix(middle);
        (Cut(frame, least, limits, mixed) > total ? highStep : lowStep) = middle;
    }
    budget.shapes = mix(lowStep);
    int used = Cut(frame, least, limits, budget.shapes);
    budget.FindEnd(coder, frame, least, lastBoost, total, used, reserve, wish);

    if(reserve.intensity > 0)
    {
        const quint32 wanted = static_cast<quint32>(std::clamp(wish.intensity, frame.start, budget.end) - frame.start);
        budget.intensity = frame.start + coder.CodeNumber(wanted, static_cast<quint32>(budget.end - frame.start) + 1);
    }
    if(budget.intensity <= frame.start)
    {
        total += reserve.dual;
        reserve.dual = 0;
    }
    budget.isDual = reserve.dual > 0 && coder.CodeFlag(wish.isDual, 1);

    // What is left goes to all bands.
    const int widthSum = EDGES[budget.end] - EDGES[frame.start];
    int left = total - used;
    const int each = left / widthSum;
    left -= widthSum * each;
    for(size_t band = frame.start; band < budget.end; band++)
    {
        const int width = GetWidth(band, 0);
        const int last = std::min(left, width);
        budget.shapes[band] += each * width + last;
        left -= last;
    }
    budget.Split(frame, limits);
    return budget;
}

// Takes the shapes away from the highest bands, until the packet says that it is enough.
void NCeltBudget::FindEnd(NOpusCoder& coder, const NFrame& frame, const NValues& least, size_t lastBoost, int& total, int& used, NReserve& reserve, const NWish& wish)
{
    const int floor = frame.channels * FINE;
    for(this->end = frame.end;; this->end--)
    {
        const size_t band = this->end - 1;
        if(band <= lastBoost)
        {
            total += reserve.end;
            return;
        }
        const int widthSum = EDGES[this->end] - EDGES[frame.start];
        const int left = total - used;
        const int each = left / widthSum;
        const int last = std::max(left - widthSum * each - (EDGES[band] - EDGES[frame.start]), 0);
        int own = this->shapes[band] + each * GetWidth(band, 0) + last;
        if(own >= std::max(least[band], floor + FINE))
        {
            constexpr size_t HIGH_BAND = 17;
            constexpr int DEPTH = 9; // 16ths of a bit for each value
            constexpr int LAST_DEPTH = 7;
            const int depth = this->end <= HIGH_BAND ? 0 : band < wish.lastEnd ? LAST_DEPTH
                                                                               : DEPTH;
            const bool isEnough = this->end <= frame.start + 2 || (own > depth * GetWidth(band, frame.sizePower) * FINE >> 4 && band <= wish.end);
            if(coder.CodeFlag(isEnough, 1))
            {
                return;
            }
            used += FINE;
            own -= FINE;
        }
        used -= this->shapes[band] + reserve.intensity;
        reserve.intensity = reserve.intensity > 0 ? NUMBER_BITS[band - frame.start] : 0;
        used += reserve.intensity;
        this->shapes[band] = own >= floor ? floor : 0;
        used += this->shapes[band];
    }
}

// Takes some bits of each band for its energy.
void NCeltBudget::Split(const NFrame& frame, const NValues& limits)
{
    constexpr int OFFSET = 21;
    const int channels = frame.channels;
    size_t band = frame.start;
    for(; band < this->end; band++)
    {
        const int width = GetWidth(band, frame.sizePower);
        const int bits = this->shapes[band] + this->rest;
        int& own = this->shapes[band];
        int& fineBits = this->fine[band];
        int excess = 0;
        if(width > 1)
        {
            excess = std::max(bits - limits[band], 0);
            own = bits - excess;
            const bool hasAngle = channels == 2 && width > 2 && !this->isDual && band < this->intensity;
            const int count = channels * width + (hasAngle ? 1 : 0);
            const int logarithm = count * (GetWidthBits(band) + static_cast<int>(frame.sizePower) * FINE);
            int offset = logarithm / 2 - count * OFFSET + (width == 2 ? count * FINE / 4 : 0);
            offset += own + offset < count * 2 * FINE ? logarithm / 4 : own + offset < count * 3 * FINE ? logarithm / 8
                                                                                                        : 0;
            fineBits = std::max(0, own + offset + count * FINE / 2) / count / FINE;
            fineBits = channels * fineBits > own / FINE ? own / channels / FINE : fineBits;
            fineBits = std::min(fineBits, MAX_FINE_BITS);
            this->isLate[band] = fineBits * count * FINE >= own + offset;
            own -= channels * fineBits * FINE;
        }
        else
        {
            excess = std::max(0, bits - channels * FINE);
            own = bits - excess;
            fineBits = 0;
            this->isLate[band] = true;
        }
        if(excess > 0)
        {
            const int more = std::min(excess / channels / FINE, MAX_FINE_BITS - fineBits);
            fineBits += more;
            this->isLate[band] = more * channels * FINE >= excess - this->rest;
            excess -= more * channels * FINE;
        }
        this->rest = excess;
    }
    for(; band < frame.end; band++)
    {
        this->fine[band] = this->shapes[band] / channels / FINE;
        this->shapes[band] = 0;
        this->isLate[band] = this->fine[band] < 1;
    }
}

}
