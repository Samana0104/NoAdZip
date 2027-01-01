#pragma once

#include "NPackLevel.h"
#include "NSampleSource.h"

namespace NoAdZip
{

// Packs sound into the blocks of WavPack. Each block can be packed on its own, so several threads can use one packer.
// It takes all kinds of samples: whole numbers, floating point numbers, and the single bits of an SACD.
class NWavpackPacker final
{
public:
    static constexpr unsigned MAX_CHANNELS = 32;

    using NSamples = NSampleSource::NSamples;

    // format: with its speakers. total: samples in each channel
    NWavpackPacker(const NSoundFormat& format, NPackLevel level, quint64 total);

    [[nodiscard]] quint32 GetBlockSize() const; // samples of each channel
    // Packs samples of all channels for the same time. This can take several blocks, with one or two channels each.
    [[nodiscard]] std::vector<quint8> Pack(std::span<const qint32> samples, quint64 number) const;

private:
    struct NPair
    {
        unsigned first = 0;
        unsigned count = 1;
    };

    [[nodiscard]] std::vector<quint8> PackPair(NSamples samples, const NPair& pair, quint64 start) const;
    [[nodiscard]] std::vector<quint8> MakeBlock(quint32 flags, quint32 crc, quint64 start, quint32 count, std::span<const quint8> parts) const;

    NSoundFormat format;
    NPackLevel level;
    quint64 total;
    quint32 flags = 0;  // that all blocks have
    unsigned speed = 0; // of single bits: how often the rate doubles
    std::vector<NPair> pairs;
};

}
