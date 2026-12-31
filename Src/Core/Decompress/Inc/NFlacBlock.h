#pragma once

#include <QtTypes>

namespace NoAdZip
{

// FLAC sound without the header of a file: 16 bits for the left and the right side, as disc images store it
class NFlacBlock final
{
public:
    NFlacBlock() = delete;

    struct NSound
    {
        std::vector<qint32> samples; // left, right, left, ...
        size_t packedSize = 0;       // how much of the input was used
    };

    // count: of samples, for both sides together. Throws DAMAGED.
    [[nodiscard]] static NSound Unpack(std::span<const quint8> packed, size_t count);
};

}
