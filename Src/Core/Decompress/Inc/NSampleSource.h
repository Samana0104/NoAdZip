#pragma once

#include "NByteSource.h"

namespace NoAdZip
{

// What the samples of sound look like
struct NSoundFormat
{
    quint32 rate = 44100;
    unsigned channels = 2;
    unsigned bits = 16;   // of one sample. It takes whole bytes, and starts at the highest bit.
    bool isFloat = false; // 32 bits
    bool isDsd = false;   // 8 single bits in each sample, the first one at the top
    quint32 speakers = 0; // the bits that WAV files use, or 0 for the usual ones

    [[nodiscard]] unsigned GetSampleSize() const
    {
        return (this->bits + 7) / 8;
    }

    // The bytes of one sample for each channel
    [[nodiscard]] unsigned GetFrameSize() const
    {
        return GetSampleSize() * this->channels;
    }
};

// Decoders for sound. They return the samples as WAV files store them.
class NSampleSource : public NByteSource
{
public:
    using NSamples = std::vector<qint32>; // left, right, left, ...

    explicit NSampleSource(const NSoundFormat& format);

    [[nodiscard]] size_t Read(quint8* out, size_t size) final;

    // Turns samples into the bytes of a WAV file.
    static void Store(std::span<const qint32> samples, const NSoundFormat& format, std::vector<quint8>& out);

protected:
    // Unpacks the next samples into an empty list. It stays empty at the end.
    virtual void ReadSamples(NSamples& samples) = 0;

    NSoundFormat format;

private:
    NSamples samples;
    std::vector<quint8> bytes;
    size_t position = 0; // in bytes
};

}
