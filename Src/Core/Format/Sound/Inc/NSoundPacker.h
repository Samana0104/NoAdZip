#pragma once

#include "NByteSink.h"
#include "NSampleReader.h"

namespace NoAdZip
{

class NSoundInput;

// Packs a sound in blocks of the same length on several threads. Used by the writers of packed sound.
class NSoundPacker final
{
public:
    using NSamples = NSampleReader::NSamples;
    // Runs on several threads at once.
    using NPack = std::function<std::vector<quint8>(std::span<const qint32> samples, quint64 number)>;
    // Gets all samples in their order. Can be empty.
    using NWatch = std::function<void(std::span<const qint32> samples)>;

    NSoundPacker() = delete;

    // blockSize: samples of each channel. The last block can have fewer. Returns the packed sizes of all blocks.
    [[nodiscard]] static std::vector<quint32> Run(const NSoundInput& sound, size_t blockSize, const NPack& pack, const NWatch& watch, NByteSink& sink);
    // The same for samples from another place, such as the single bits of an SACD
    [[nodiscard]] static std::vector<quint32> Run(NSourcePtr source, const NSoundFormat& format, size_t blockSize, const NPack& pack, const NWatch& watch, NByteSink& sink);
    // Throws UNSUPPORTED for a kind of samples that a format cannot store.
    static void CheckFormat(const NSoundInput& sound, unsigned maxChannels, unsigned maxBits, const QString& suffix);
};

}
