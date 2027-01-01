#pragma once

#include <QByteArray>

#include "NSampleSource.h"

namespace NoAdZip
{

// Unpacks the frames of Monkey's Audio. Each frame can be unpacked on its own.
class NMonkeyFrame final
{
public:
    static constexpr int FIRST_VERSION = 3800; // the oldest one that this knows
    static constexpr int LAST_LEVEL = 5000;

    struct NSettings
    {
        NSoundFormat format;
        int version = 0;
        int level = 0; // 1000 (fast) to 5000 (slow)
    };

    NMonkeyFrame() = delete;

    // Appends the samples. packed: whole words of 32 bits. skippedBits: at the start of them. count: of samples in each channel
    // Throws DAMAGED or CHECKSUM.
    static void Unpack(QByteArray packed, size_t skippedBits, const NSettings& settings, size_t count, NSampleSource::NSamples& out);
};

}
