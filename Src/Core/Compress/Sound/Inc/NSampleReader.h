#pragma once

#include "NSampleSource.h"

namespace NoAdZip
{

// Cuts the bytes of a WAV file into blocks of samples. The opposite of NSampleSource.
class NSampleReader final
{
public:
    using NSamples = NSampleSource::NSamples;

    NSampleReader(NSourcePtr source, const NSoundFormat& format);

    // The next samples, count for each channel. Fewer at the end, and none behind it. Floating point numbers keep their bits.
    // Samples always use all bits of their bytes, so nothing of them gets lost.
    [[nodiscard]] NSamples Read(size_t count);

private:
    static constexpr qint32 UNSIGNED_ZERO = 0x80; // samples of one byte have no sign

    NSourcePtr source;
    unsigned channels;
    unsigned sampleSize;
    qint32 zero; // of samples without a sign
    std::vector<quint8> bytes;
};

}
