#pragma once

#include "NVorbisBook.h"

namespace NoAdZip
{

// A rough curve of the spectrum. What the packets store is multiplied with it.
class NVorbisFloor
{
public:
    using NBooks = std::vector<NVorbisBook>;

    NVorbisFloor() = default;
    NVorbisFloor(const NVorbisFloor&) = delete;
    NVorbisFloor& operator=(const NVorbisFloor&) = delete;
    virtual ~NVorbisFloor() = default;

    // Fills the curve. Returns false if the channel is silent.
    [[nodiscard]] virtual bool ReadCurve(NVorbisBits& bits, const NBooks& books, std::span<float> curve) const = 0;

    // Reads how the curves of a stream are stored. Throws DAMAGED.
    [[nodiscard]] static std::unique_ptr<NVorbisFloor> Make(NVorbisBits& bits, const NBooks& books);
};

using NVorbisFloorPtr = std::unique_ptr<NVorbisFloor>;

}
