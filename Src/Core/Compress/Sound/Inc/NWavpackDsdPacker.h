#pragma once

#include <QByteArray>

namespace NoAdZip
{

// Packs the sound of an SACD for WavPack: single bits instead of samples
class NWavpackDsdPacker final
{
public:
    NWavpackDsdPacker() = delete;

    // Each sample holds 8 bits of one channel, the first one at the top. speed: how often the rate doubles
    [[nodiscard]] static QByteArray Pack(std::span<const qint32> samples, size_t channelCount, quint8 speed);
};

}
