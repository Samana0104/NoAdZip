#include "NVorbisLines.h"

namespace NoAdZip
{

namespace
{

[[nodiscard]] float GetValue(int height)
{
    const std::array<float, 256>& values = NVorbisLines::GetValues();
    return values[std::min(static_cast<size_t>(height), values.size() - 1)];
}

}

NVorbisLines::NVorbisLines(std::vector<size_t> places, size_t step)
    : places(std::move(places))
    , step(static_cast<int>(step))
    , order(this->places.size())
{
    std::iota(this->order.begin(), this->order.end(), size_t{ 0 });
    std::ranges::sort(this->order, {}, [this](size_t index)
                      {
                          return this->places[index];
                      });
    // The closest points on both sides
    for(size_t index = 2; index < this->places.size(); index++)
    {
        size_t low = 0;
        size_t high = 1;
        for(size_t other = 0; other < index; other++)
        {
            const size_t place = this->places[other];
            low = place < this->places[index] && place > this->places[low] ? other : low;
            high = place > this->places[index] && place < this->places[high] ? other : high;
        }
        this->neighbors.emplace_back(low, high);
    }
}

bool NVorbisLines::AreDifferent(std::span<const size_t> places)
{
    std::vector<size_t> sorted(places.begin(), places.end());
    std::ranges::sort(sorted);
    const bool hasSame = std::ranges::adjacent_find(sorted) != sorted.end();
    return !hasSame;
}

NVorbisLines::NRoom NVorbisLines::GetRoom(size_t index, std::span<const int> heights) const
{
    const auto& [low, high] = this->neighbors[index - 2];
    const int width = static_cast<int>(this->places[high] - this->places[low]);
    const int change = std::abs(heights[high] - heights[low]) * static_cast<int>(this->places[index] - this->places[low]) / width;
    NRoom room;
    room.line = heights[high] < heights[low] ? heights[low] - change : heights[low] + change;
    room.above = GetHeightCount() - room.line;
    room.below = room.line;
    room.both = std::min(room.above, room.below) * 2;
    return room;
}

void NVorbisLines::Draw(std::span<const int> numbers, std::span<float> curve) const
{
    std::vector<int> heights{ std::clamp(numbers[0], 0, GetHeightCount() - 1), std::clamp(numbers[1], 0, GetHeightCount() - 1) };
    std::vector<bool> isUsed(numbers.size());
    isUsed[0] = true;
    isUsed[1] = true;
    for(size_t index = 2; index < numbers.size(); index++)
    {
        const NRoom room = GetRoom(index, heights);
        const int number = numbers[index];
        int height = room.line;
        if(number != 0)
        {
            const auto& [low, high] = this->neighbors[index - 2];
            isUsed[low] = true;
            isUsed[high] = true;
            isUsed[index] = true;
            if(number >= room.both)
            {
                height = room.above > room.below ? number - room.below + room.line : room.line - number + room.above - 1;
            }
            else
            {
                height = number % 2 == 1 ? room.line - (number + 1) / 2 : room.line + number / 2;
            }
        }
        heights.push_back(std::clamp(height, 0, GetHeightCount() - 1));
    }
    size_t last = this->order.front();
    size_t end = 0;
    for(const size_t index : this->order)
    {
        if(isUsed[index] && index != last)
        {
            end = this->places[index];
            DrawLine(this->places[last], heights[last] * this->step, end, heights[index] * this->step, curve);
            last = index;
        }
    }
    if(end < curve.size())
    {
        std::ranges::fill(curve.subspan(end), GetValue(heights[last] * this->step));
    }
}

std::vector<int> NVorbisLines::FindNumbers(std::span<const int> wanted, int tolerance) const
{
    std::vector<int> numbers{ wanted[0], wanted[1] };
    std::vector<int> heights = numbers;
    for(size_t index = 2; index < wanted.size(); index++)
    {
        const NRoom room = GetRoom(index, heights);
        const int distance = wanted[index] - room.line;
        int number = 0;
        if(std::abs(distance) > tolerance)
        {
            number = distance < 0 ? -2 * distance - 1 : 2 * distance;
            if(number >= room.both)
            {
                number = room.above > room.below ? distance + room.below : room.above - 1 - distance;
            }
        }
        numbers.push_back(number);
        heights.push_back(number == 0 ? room.line : wanted[index]);
    }
    return numbers;
}

void NVorbisLines::DrawLine(size_t start, int startHeight, size_t end, int endHeight, std::span<float> curve)
{
    const int width = static_cast<int>(end - start);
    const int base = (endHeight - startHeight) / width;
    const int rest = std::abs(endHeight - startHeight) - std::abs(base * width);
    const int more = endHeight < startHeight ? base - 1 : base + 1;
    int height = startHeight;
    int error = 0;
    for(size_t place = start; place < std::min(end, curve.size()); place++)
    {
        curve[place] = GetValue(height);
        error += rest;
        if(error >= width)
        {
            error -= width;
            height += more;
        }
        else
        {
            height += base;
        }
    }
}

const std::vector<size_t>& NVorbisLines::GetPlaces() const
{
    return this->places;
}

int NVorbisLines::GetHeightCount() const
{
    static constexpr std::array<int, 4> COUNTS{ 256, 128, 86, 64 };
    return COUNTS[static_cast<size_t>(this->step) - 1];
}

unsigned NVorbisLines::GetHeightBits() const
{
    return static_cast<unsigned>(std::bit_width(static_cast<quint32>(GetHeightCount() - 1)));
}

const std::array<float, 256>& NVorbisLines::GetValues()
{
    static const std::array<float, 256> VALUES = []
    {
        constexpr double RANGE = 7; // powers of 10
        std::array<float, 256> values{};
        for(size_t index = 0; index < values.size(); index++)
        {
            values[index] = static_cast<float>(std::pow(10.0, RANGE * static_cast<double>(index + 1) / static_cast<double>(values.size()) - RANGE));
        }
        return values;
    }();
    return VALUES;
}

}
