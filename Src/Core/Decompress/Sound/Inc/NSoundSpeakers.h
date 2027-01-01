#pragma once

#include "NSampleSource.h"

namespace NoAdZip
{

// The places of the speakers, with the bits that WAV files use. The channels have the order of these bits.
class NSoundSpeakers final
{
public:
    enum NSpeaker : quint32
    {
        FRONT_LEFT = 0x1,
        FRONT_RIGHT = 0x2,
        FRONT_CENTER = 0x4,
        DEEP = 0x8,
        BACK_LEFT = 0x10,
        BACK_RIGHT = 0x20,
        FRONT_LEFT_CENTER = 0x40,
        FRONT_RIGHT_CENTER = 0x80,
        BACK_CENTER = 0x100,
        SIDE_LEFT = 0x200,
        SIDE_RIGHT = 0x400
    };

    NSoundSpeakers() = delete;

    // The ones that the format names, or the usual ones for this number of channels
    [[nodiscard]] static quint32 Get(const NSoundFormat& format);
    // Ogg files have their own order. Returns the channel there for each one of these speakers, or nothing if they cannot be stored.
    [[nodiscard]] static std::optional<std::vector<size_t>> FindOggOrder(quint32 speakers);
};

}
