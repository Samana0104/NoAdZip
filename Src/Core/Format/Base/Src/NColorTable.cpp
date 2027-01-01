#include "NColorTable.h"

#include "NPngImage.h"

namespace NoAdZip
{

namespace
{

constexpr int BYTE_BITS = 8;

[[nodiscard]] quint32 MakeKey(const NColorTable::NColor& color)
{
    return static_cast<quint32>(color[0]) | static_cast<quint32>(color[1]) << BYTE_BITS | static_cast<quint32>(color[2]) << (BYTE_BITS * 2);
}

struct NCount
{
    NColorTable::NColor color{};
    quint64 count = 0;
};

// Colors that are close to each other, and will become one
struct NBox
{
    std::span<NCount> counts;
    size_t axis = 0;    // where the colors are the most different
    quint64 weight = 0; // how much it helps to cut the box

    explicit NBox(std::span<NCount> counts)
        : counts(counts)
    {
        int width = -1;
        for(size_t channel = 0; channel < NColorTable::NColor().size(); channel++)
        {
            const auto [least, most] = std::ranges::minmax(counts, {}, [channel](const NCount& item)
                                                           {
                                                               return item.color[channel];
                                                           });
            const int distance = most.color[channel] - least.color[channel];
            if(distance > width)
            {
                width = distance;
                this->axis = channel;
            }
        }
        quint64 total = 0;
        for(const NCount& item : counts)
        {
            total += item.count;
        }
        this->weight = total * static_cast<quint64>(width);
    }
};

}

NColorTable::NColorTable(std::vector<NColor> colors)
    : colors(std::move(colors))
{
}

NColorTable NColorTable::Choose(std::span<const quint8> pixels, size_t maxCount)
{
    std::map<quint32, NCount> found;
    for(size_t start = 0; start + NPngImage::PIXEL_SIZE <= pixels.size(); start += NPngImage::PIXEL_SIZE)
    {
        const NColor color{ pixels[start], pixels[start + 1], pixels[start + 2] };
        NCount& item = found[MakeKey(color)];
        item.color = color;
        item.count++;
    }
    std::vector<NCount> counts;
    for(const auto& [key, item] : found)
    {
        counts.push_back(item);
    }
    std::vector<NColor> colors;
    if(counts.size() <= maxCount)
    {
        std::ranges::transform(counts, std::back_inserter(colors), &NCount::color);
        return NColorTable(std::move(colors));
    }
    // Cuts the box with the largest differences in two, until there are enough.
    std::vector<NBox> boxes{ NBox(counts) };
    while(boxes.size() < maxCount)
    {
        const auto widest = std::ranges::max_element(boxes, {}, &NBox::weight);
        const std::span<NCount> all = widest->counts;
        std::ranges::sort(all, {}, [axis = widest->axis](const NCount& item)
                          {
                              return item.color[axis];
                          });
        quint64 total = 0;
        for(const NCount& item : all)
        {
            total += item.count;
        }
        quint64 sum = 0;
        size_t half = 0;
        while(half + 1 < all.size() && (sum + all[half].count <= total / 2 || half == 0))
        {
            sum += all[half].count;
            half++;
        }
        *widest = NBox(all.first(half));
        boxes.emplace_back(all.subspan(half));
    }
    for(const NBox& box : boxes)
    {
        std::array<quint64, NColor().size()> sums{};
        quint64 total = 0;
        for(const NCount& item : box.counts)
        {
            total += item.count;
            for(size_t channel = 0; channel < sums.size(); channel++)
            {
                sums[channel] += item.count * item.color[channel];
            }
        }
        colors.push_back({ static_cast<quint8>((sums[0] + total / 2) / total), static_cast<quint8>((sums[1] + total / 2) / total), static_cast<quint8>((sums[2] + total / 2) / total) });
    }
    return NColorTable(std::move(colors));
}

const std::vector<NColorTable::NColor>& NColorTable::GetColors() const
{
    return this->colors;
}

quint8 NColorTable::Find(const NColor& color)
{
    const quint32 key = MakeKey(color);
    const auto place = this->known.constFind(key);
    if(place != this->known.cend())
    {
        return *place;
    }
    int least = std::numeric_limits<int>::max();
    quint8 best = 0;
    for(size_t number = 0; number < this->colors.size(); number++)
    {
        int distance = 0;
        for(size_t channel = 0; channel < color.size(); channel++)
        {
            const int step = int{ color[channel] } - this->colors[number][channel];
            distance += step * step;
        }
        if(distance < least)
        {
            least = distance;
            best = static_cast<quint8>(number);
        }
    }
    this->known.insert(key, best);
    return best;
}

}
