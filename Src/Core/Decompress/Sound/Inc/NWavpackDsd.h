#pragma once

#include <QByteArray>

#include "NSampleSource.h"

namespace NoAdZip
{

// Unpacks the sound of an SACD that WavPack packed: single bits instead of samples
class NWavpackDsd final
{
public:
    NWavpackDsd() = delete;

    // Each result holds 8 bits of one channel, the first one at the top. Throws DAMAGED.
    [[nodiscard]] static NSampleSource::NSamples Unpack(const QByteArray& packed, size_t count, size_t channelCount);
};

}
