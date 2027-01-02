#pragma once

#include "NAdxDecoder.h"

namespace NoAdZip
{

// Packs sound with 16 bits as ADX.
class NAdxPacker final
{
public:
    static constexpr size_t PART_SIZE = 18; // of a block, for one channel
    static constexpr size_t COUNT = 32;     // samples in a block
    static constexpr quint16 CUTOFF = 500;

    NAdxPacker(unsigned channels, quint32 rate);

    // Packs the next block: left, right, left, ... Missing samples at the end are 0.
    [[nodiscard]] std::vector<quint8> Pack(std::span<const qint16> samples);

private:
    using NLast = std::pair<int, int>;

    // Writes one part with this size of the steps. Returns how far the result is away from the samples.
    [[nodiscard]] quint64 Write(const std::array<int, COUNT>& samples, int size, NLast& last, std::span<quint8> out) const;

    unsigned channels;
    NAdxDecoder::NGuess guess;
    std::vector<NLast> last; // the two last samples of each channel, as a decoder has them
};

}
