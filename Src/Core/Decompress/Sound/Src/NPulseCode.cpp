#include "NPulseCode.h"

namespace NoAdZip
{

namespace
{

constexpr size_t MAX_ROW = 15; // One of the two numbers is always below this, or the code would need more than 32 bits.
constexpr size_t MAX_COLUMN = NPulseCode::MAX_SIZE + 2;

// How many lists there are, if the first number is not below 0
using NCounts = std::array<std::array<quint32, MAX_COLUMN>, MAX_ROW>;

[[nodiscard]] const NCounts& GetCounts()
{
    static const NCounts COUNTS = []
    {
        NCounts counts{};
        counts[0][0] = 1;
        for(size_t size = 1; size < MAX_ROW; size++)
        {
            for(size_t sum = 1; sum < MAX_COLUMN; sum++)
            {
                counts[size][sum] = counts[size - 1][sum] + counts[size][sum - 1] + counts[size - 1][sum - 1];
            }
        }
        return counts;
    }();
    return COUNTS;
}

// The table is the same for both directions.
[[nodiscard]] quint32 CountHalf(size_t size, int sum)
{
    const size_t other = static_cast<size_t>(sum);
    return GetCounts()[std::min(size, other)][std::max(size, other)];
}

[[nodiscard]] quint32 CountAll(size_t size, int sum)
{
    const quint32 count = CountHalf(size, sum) + CountHalf(size, sum + 1);
    return count;
}

// True if the lists can be counted with 32 bits
[[nodiscard]] bool IsPossible(size_t size, int sum)
{
    static constexpr std::array<size_t, 15> MAX_SIZES{ 32767, 32767, 32767, 1476, 283, 109, 60, 40, 29, 24, 20, 18, 16, 14, 13 };
    static constexpr std::array<int, 15> MAX_SUMS{ 32767, 32767, 32767, 32767, 1172, 238, 95, 53, 36, 27, 22, 18, 16, 15, 13 };
    if(size >= MAX_SUMS.size() - 1)
    {
        return sum < static_cast<int>(MAX_SIZES.size()) - 1 && size <= MAX_SIZES[static_cast<size_t>(sum)];
    }
    return sum <= MAX_SUMS[size];
}

// The bits for so many values, in parts of a bit. Both sides of a file need exactly the same, so this only uses whole numbers.
[[nodiscard]] int GetLogarithm(quint32 value)
{
    constexpr int STEPS = 4;
    constexpr quint32 ONE = 0x8000;
    const int bits = std::bit_width(value);
    if(std::has_single_bit(value))
    {
        return (bits - 1) * NOpusCoder::FINE;
    }
    value = bits > 16 ? ((value - 1) >> (bits - 16)) + 1 : value << (16 - bits);
    int result = (bits - 1) * NOpusCoder::FINE;
    for(int part = NOpusCoder::FINE, step = 0; step < STEPS; step++, part /= 2)
    {
        const quint32 isTwo = value >> 16;
        result += isTwo != 0 ? part : 0;
        value = (value + isTwo) >> isTwo;
        value = (value * value + ONE - 1) >> 15;
    }
    return result + (value > ONE ? 1 : 0);
}

// What each choice needs, for a list of this size
[[nodiscard]] const std::vector<int>& GetTable(size_t size)
{
    static const std::vector<std::vector<int>> TABLES = []
    {
        std::vector<std::vector<int>> tables;
        for(size_t length = 0; length <= NPulseCode::MAX_SIZE; length++)
        {
            std::vector<int>& table = tables.emplace_back(1, 0);
            for(int choice = 1; length > 0 && choice <= NPulseCode::MAX_CHOICE && IsPossible(length, NPulseCode::GetSum(choice)); choice++)
            {
                table.push_back(GetLogarithm(CountAll(length, NPulseCode::GetSum(choice))));
            }
        }
        return tables;
    }();
    return TABLES[size];
}

[[nodiscard]] quint32 GetNumber(std::span<const int> pulses)
{
    quint32 number = pulses.back() < 0 ? 1 : 0;
    int sum = std::abs(pulses.back());
    for(size_t index = pulses.size() - 1; index > 0; index--)
    {
        const int pulse = pulses[index - 1];
        const size_t size = pulses.size() - index + 1;
        number += CountHalf(size, sum);
        sum += std::abs(pulse);
        number += pulse < 0 ? CountHalf(size, sum + 1) : 0;
    }
    return number;
}

}

float NPulseCode::Code(NOpusCoder& coder, std::span<int> pulses, int sum)
{
    quint32 number = coder.CodeNumber(coder.IsWriting() ? GetNumber(pulses) : 0, CountAll(pulses.size(), sum));
    float squares = 0;
    int left = sum;
    for(size_t index = 0; index < pulses.size(); index++)
    {
        const size_t size = pulses.size() - index;
        int pulse = 0;
        if(size == 1)
        {
            pulse = number != 0 ? -left : left;
        }
        else
        {
            const quint32 half = CountHalf(size, left + 1);
            const bool isNegative = number >= half;
            number -= isNegative ? half : 0;
            int rest = left;
            while(rest > 0 && CountHalf(size, rest) > number)
            {
                rest--;
            }
            number -= CountHalf(size, rest);
            pulse = isNegative ? rest - left : left - rest;
            left = rest;
        }
        pulses[index] = pulse;
        squares += static_cast<float>(pulse) * static_cast<float>(pulse);
    }
    return squares;
}

int NPulseCode::FindChoice(size_t size, int budget)
{
    const std::vector<int>& table = GetTable(size);
    const auto found = std::ranges::lower_bound(table, budget);
    if(found == table.end())
    {
        return static_cast<int>(table.size()) - 1;
    }
    if(found == table.begin())
    {
        return 0;
    }
    const int high = static_cast<int>(found - table.begin());
    const bool isLow = budget - *std::prev(found) <= *found - budget;
    return isLow ? high - 1 : high;
}

int NPulseCode::GetSum(int choice)
{
    constexpr int FULL = 8; // Sums above this have larger and larger steps.
    return choice < FULL ? choice : (FULL + choice % FULL) << (choice / FULL - 1);
}

int NPulseCode::GetBits(size_t size, int choice)
{
    return GetTable(size)[static_cast<size_t>(choice)];
}

int NPulseCode::GetMostBits(size_t size)
{
    return GetTable(size).back();
}

}
