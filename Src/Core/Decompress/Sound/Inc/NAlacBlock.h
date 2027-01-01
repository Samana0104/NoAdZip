#pragma once

#include <QByteArray>

#include "NSampleSource.h"

namespace NoAdZip
{

// Unpacks the packets of the Apple Lossless Audio Codec. Each packet can be unpacked on its own.
class NAlacBlock final
{
public:
    struct NConfig
    {
        quint32 frameCount = 0; // samples in each channel of a full packet
        unsigned bits = 0;
        quint32 riceHistory = 0;
        quint32 riceStart = 0;
        quint32 riceLimit = 0;
        unsigned channels = 0;
        quint32 rate = 0;
    };

    NAlacBlock() = delete;

    // Reads the settings that the file stores. Throws DAMAGED.
    [[nodiscard]] static NConfig ReadConfig(QByteArrayView data);
    // The places of the channels in a WAV file, in the order in which packets store them. Packets start with the center.
    [[nodiscard]] static std::span<const quint8> GetOrder(unsigned channels);
    // Appends the samples of one packet, in the order of the channels that WAV files use. Throws DAMAGED.
    static void Unpack(const QByteArray& packet, const NConfig& config, NSampleSource::NSamples& out);
};

}
