#include "NJbig2Regions.h"

namespace NoAdZip
{

namespace
{

// The points around the next one that count, starting with the lowest bit
constexpr NJbig2Place FREE{ 0, 0 }; // the file chooses the point

constexpr std::array<NJbig2Place, 16> LAYOUT_0{ { { -1, 0 }, { -2, 0 }, { -3, 0 }, { -4, 0 }, FREE, { 2, -1 }, { 1, -1 }, { 0, -1 }, { -1, -1 }, { -2, -1 }, FREE, FREE, { 1, -2 }, { 0, -2 }, { -1, -2 }, FREE } };
constexpr std::array<NJbig2Place, 13> LAYOUT_1{ { { -1, 0 }, { -2, 0 }, { -3, 0 }, FREE, { 2, -1 }, { 1, -1 }, { 0, -1 }, { -1, -1 }, { -2, -1 }, { 2, -2 }, { 1, -2 }, { 0, -2 }, { -1, -2 } } };
constexpr std::array<NJbig2Place, 10> LAYOUT_2{ { { -1, 0 }, { -2, 0 }, FREE, { 1, -1 }, { 0, -1 }, { -1, -1 }, { -2, -1 }, { 1, -2 }, { 0, -2 }, { -1, -2 } } };
constexpr std::array<NJbig2Place, 10> LAYOUT_3{ { { -1, 0 }, { -2, 0 }, { -3, 0 }, { -4, 0 }, FREE, { 1, -1 }, { 0, -1 }, { -1, -1 }, { -2, -1 }, { -3, -1 } } };

[[nodiscard]] std::span<const NJbig2Place> GetLayout(unsigned number)
{
    const std::array<std::span<const NJbig2Place>, 4> layouts{ LAYOUT_0, LAYOUT_1, LAYOUT_2, LAYOUT_3 };
    return layouts[number % layouts.size()];
}

}

NBitPicture NJbig2Regions::ReadPoints(NMqDecoder& decoder, NContexts& contexts, const NPoints& settings)
{
    constexpr std::array<size_t, 4> REPEAT_CONTEXTS{ 0x9B25, 0x0795, 0x00E5, 0x0195 };
    std::vector<NJbig2Place> layout(GetLayout(settings.layout).begin(), GetLayout(settings.layout).end());
    size_t nextFree = 0;
    qint64 margin = 0; // where a row has neighbors outside of the picture
    for(NJbig2Place& place : layout)
    {
        if(place.x == 0 && place.y == 0)
        {
            place = settings.places[nextFree];
            nextFree++;
        }
        margin = std::max<qint64>(margin, std::abs(place.x));
    }
    NBitPicture picture(settings.width, settings.height);
    bool isRepeated = false;
    std::vector<const quint8*> neighbors(layout.size());
    for(quint32 y = 0; y < settings.height && settings.width > 0; y++)
    {
        quint8* const row = picture.GetRow(y);
        if(settings.canRepeat)
        {
            isRepeated = isRepeated != (decoder.Decode(contexts[REPEAT_CONTEXTS[settings.layout % REPEAT_CONTEXTS.size()]]) != 0);
            if(isRepeated)
            {
                if(y > 0)
                {
                    std::copy_n(picture.GetRow(y - 1), settings.width, row);
                }
                continue;
            }
        }
        const bool hasAbove = std::ranges::all_of(layout, [y](const NJbig2Place& place)
                                                  {
                                                      return place.y <= 0 && -qint64{ place.y } <= y;
                                                  });
        for(size_t index = 0; index < layout.size() && hasAbove; index++)
        {
            neighbors[index] = picture.GetRow(static_cast<quint32>(y + layout[index].y)) + layout[index].x;
        }
        for(quint32 x = 0; x < settings.width; x++)
        {
            if(settings.skip != nullptr && settings.skip->Get(x, y) != 0)
            {
                continue;
            }
            size_t context = 0;
            if(hasAbove && x >= margin && x + margin < settings.width)
            {
                for(size_t index = 0; index < neighbors.size(); index++)
                {
                    context |= static_cast<size_t>(neighbors[index][x]) << index;
                }
            }
            else
            {
                for(size_t index = 0; index < layout.size(); index++)
                {
                    context |= static_cast<size_t>(picture.Get(qint64{ x } + layout[index].x, qint64{ y } + layout[index].y)) << index;
                }
            }
            row[x] = decoder.Decode(contexts[context]);
        }
    }
    return picture;
}

NBitPicture NJbig2Regions::ReadChanges(NMqDecoder& decoder, NContexts& contexts, const NChanges& settings)
{
    constexpr std::array<size_t, 2> REPEAT_CONTEXTS{ 0x100, 0x080 };
    NBitPicture picture(settings.width, settings.height);
    const NBitPicture& original = *settings.original;
    bool isRepeated = false;
    for(quint32 row = 0; row < settings.height; row++)
    {
        if(settings.canRepeat)
        {
            isRepeated = isRepeated != (decoder.Decode(contexts[REPEAT_CONTEXTS[settings.layout]]) != 0);
        }
        const qint64 y = row;
        const qint64 otherY = y - settings.moveY;
        for(quint32 column = 0; column < settings.width; column++)
        {
            const qint64 x = column;
            const qint64 otherX = x - settings.moveX;
            if(isRepeated)
            {
                // The point is the same if all points around it have one color.
                const quint8 middle = original.Get(otherX, otherY);
                bool isSame = true;
                for(qint64 stepY = -1; stepY <= 1; stepY++)
                {
                    for(qint64 stepX = -1; stepX <= 1; stepX++)
                    {
                        isSame = isSame && original.Get(otherX + stepX, otherY + stepY) == middle;
                    }
                }
                if(isSame)
                {
                    picture.GetRow(row)[column] = middle;
                    continue;
                }
            }
            size_t context = 0;
            unsigned bit = 0;
            const auto add = [&context, &bit](quint8 point)
            {
                context |= static_cast<size_t>(point) << bit;
                bit++;
            };
            add(picture.Get(x - 1, y));
            add(picture.Get(x + 1, y - 1));
            add(picture.Get(x, y - 1));
            add(settings.layout == 0 ? picture.Get(x + settings.places[0].x, y + settings.places[0].y) : picture.Get(x - 1, y - 1));
            add(original.Get(otherX + 1, otherY + 1));
            add(original.Get(otherX, otherY + 1));
            if(settings.layout == 0)
            {
                add(original.Get(otherX - 1, otherY + 1));
            }
            add(original.Get(otherX + 1, otherY));
            add(original.Get(otherX, otherY));
            add(original.Get(otherX - 1, otherY));
            if(settings.layout == 0)
            {
                add(original.Get(otherX + 1, otherY - 1));
            }
            add(original.Get(otherX, otherY - 1));
            if(settings.layout == 0)
            {
                add(original.Get(otherX + settings.places[1].x, otherY + settings.places[1].y));
            }
            picture.GetRow(row)[column] = decoder.Decode(contexts[context]);
        }
    }
    return picture;
}

}
