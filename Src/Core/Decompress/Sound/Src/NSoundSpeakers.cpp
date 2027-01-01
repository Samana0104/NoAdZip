#include "NSoundSpeakers.h"

namespace NoAdZip
{

quint32 NSoundSpeakers::Get(const NSoundFormat& format)
{
    static constexpr std::array<quint32, 9> USUAL{ 0, 0x4, 0x3, 0x7, 0x33, 0x37, 0x3F, 0x13F, 0x63F };
    const quint32 usual = format.channels < USUAL.size() ? USUAL[format.channels] : 0;
    return format.speakers == 0 ? usual : format.speakers;
}

std::optional<std::vector<size_t>> NSoundSpeakers::FindOggOrder(quint32 speakers)
{
    static const std::array<std::vector<NSpeaker>, 9> LAYOUTS{ {
        {},
        { FRONT_CENTER },
        { FRONT_LEFT, FRONT_RIGHT },
        { FRONT_LEFT, FRONT_CENTER, FRONT_RIGHT },
        { FRONT_LEFT, FRONT_RIGHT, BACK_LEFT, BACK_RIGHT },
        { FRONT_LEFT, FRONT_CENTER, FRONT_RIGHT, BACK_LEFT, BACK_RIGHT },
        { FRONT_LEFT, FRONT_CENTER, FRONT_RIGHT, BACK_LEFT, BACK_RIGHT, DEEP },
        { FRONT_LEFT, FRONT_CENTER, FRONT_RIGHT, BACK_LEFT, BACK_RIGHT, BACK_CENTER, DEEP },
        { FRONT_LEFT, FRONT_CENTER, FRONT_RIGHT, SIDE_LEFT, SIDE_RIGHT, BACK_LEFT, BACK_RIGHT, DEEP },
    } };
    constexpr quint32 BACK = BACK_LEFT | BACK_RIGHT;
    constexpr quint32 SIDES = SIDE_LEFT | SIDE_RIGHT;
    // Two speakers behind the listener can be called back or side. They have the same place among the others, unless there is one between.
    const bool hasOnlySides = (speakers & BACK) == 0 && (speakers & SIDES) == SIDES;
    const size_t count = static_cast<size_t>(std::popcount(speakers));
    if(count == 1)
    {
        return std::vector<size_t>{ 0 };
    }
    if(count == 0 || count >= LAYOUTS.size())
    {
        return std::nullopt;
    }
    std::vector<size_t> order(count);
    for(size_t channel = 0; channel < count; channel++)
    {
        quint32 speaker = LAYOUTS[count][channel];
        if(hasOnlySides)
        {
            speaker = speaker == BACK_LEFT ? SIDE_LEFT : speaker == BACK_RIGHT ? SIDE_RIGHT
                                                                               : speaker;
        }
        if((speakers & speaker) == 0)
        {
            return std::nullopt;
        }
        order[static_cast<size_t>(std::popcount(speakers & (speaker - 1)))] = channel;
    }
    return order;
}

}
