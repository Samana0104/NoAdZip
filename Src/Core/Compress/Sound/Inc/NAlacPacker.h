#pragma once

#include <QByteArray>

#include "NPackLevel.h"
#include "NSampleSource.h"

namespace NoAdZip
{

// Packs sound into the packets of the Apple Lossless Audio Codec. Each packet can be packed on its own, so several threads can
// use one packer.
class NAlacPacker final
{
public:
    static constexpr quint32 BLOCK_SIZE = 4096; // samples of each channel in a packet
    static constexpr unsigned MAX_CHANNELS = 8;

    // Samples of one byte are stored with two.
    NAlacPacker(const NSoundFormat& format, NPackLevel level);

    // samples: one block, or less at the end of the sound
    [[nodiscard]] std::vector<quint8> Pack(std::span<const qint32> samples) const;
    // The settings that the file has to store
    [[nodiscard]] QByteArray MakeConfig() const;
    [[nodiscard]] unsigned GetBits() const; // of a stored sample

private:
    NSoundFormat format;
    NPackLevel level;
    unsigned bits;
};

}
