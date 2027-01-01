#pragma once

#include "NSampleReader.h"

namespace NoAdZip
{

// Sound as floating point numbers, where 1 is the loudest. Encoders that lose a part of the sound use it, because most of them only
// know some rates and numbers of channels.
class NWaveReader final
{
public:
    // channels and rate: what comes out. Only sound with more than two channels can be mixed, and only to two.
    NWaveReader(NSourcePtr source, const NSoundFormat& format, unsigned channels, quint32 rate);

    // The next samples, count for each channel: left, right, left, ... Fewer at the end, and none behind it
    [[nodiscard]] std::vector<float> Read(size_t count);
    // How many samples come out of this many
    [[nodiscard]] static quint64 GetCount(quint64 count, quint32 oldRate, quint32 rate);
    [[nodiscard]] unsigned GetChannels() const;

private:
    [[nodiscard]] std::vector<float> ReadPlain(size_t count);
    [[nodiscard]] std::vector<float> Resample(size_t count);
    void MakeMix(quint32 speakers);

    NSampleReader reader;
    NSoundFormat format;
    unsigned channels;
    quint32 rate;
    std::vector<std::array<float, 2>> mix; // how loud each channel is in the two new ones, or empty

    // For a new rate
    double reach = 0;           // samples on both sides that have a part in a new one
    std::vector<float> waiting; // old samples
    qint64 waitingStart = 0;    // their place in the sound
    quint64 position = 0;       // of the next new sample
    quint64 oldCount = 0;
    bool isAtEnd = false;
};

}
