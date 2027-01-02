#pragma once

#include <QByteArray>

#include "NSampleSource.h"

namespace NoAdZip
{

// The sound of old Flash movies: steps from one sample to the next, with 2 to 5 bits for each one
class NFlashStepDecoder final
{
public:
    NFlashStepDecoder() = delete;

    // data: of the whole sound. count: samples in each channel
    [[nodiscard]] static NSampleSource::NSamples Unpack(const QByteArray& data, unsigned channels, size_t count);
};

}
