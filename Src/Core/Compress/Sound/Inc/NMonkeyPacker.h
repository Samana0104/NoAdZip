#pragma once

#include "NSampleSource.h"

namespace NoAdZip
{

// Packs sound into the frames of Monkey's Audio. Each frame can be packed on its own.
class NMonkeyPacker final
{
public:
    static constexpr int VERSION = 3990;
    static constexpr unsigned MAX_CHANNELS = 2;
    static constexpr unsigned MAX_BITS = 24;

    NMonkeyPacker() = delete;

    // Samples of each channel in a frame. level: 1000 (fast) to 5000 (slow)
    [[nodiscard]] static size_t GetBlockSize(int level);
    // The bytes are in reading order. The file stores them as words with the lowest byte first.
    [[nodiscard]] static std::vector<quint8> Pack(std::span<const qint32> samples, const NSoundFormat& format, int level);
};

}
