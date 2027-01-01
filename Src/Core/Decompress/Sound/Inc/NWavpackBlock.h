#pragma once

#include <QByteArray>

#include "NSampleSource.h"

namespace NoAdZip
{

// Unpacks the blocks of WavPack. Each block holds one or two channels, and can be unpacked on its own.
class NWavpackBlock final
{
public:
    static constexpr qsizetype HEAD_SIZE = 32;
    // The flags hold the place in this list. Other rates need a part of their own.
    static constexpr std::array<quint32, 15> RATES{ 6000, 8000, 9600, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000, 64000, 88200, 96000, 192000 };

    enum NFlag : quint32
    {
        SAMPLE_SIZE_MASK = 0x03, // bytes of a sample, less one
        MONO = 0x04,
        HYBRID = 0x08, // lossy
        JOINT = 0x10,  // the first channel holds the difference
        IS_FLOAT = 0x80,
        IS_LARGE = 0x100,    // samples of about 32 bits
        HAS_BITRATE = 0x200, // hybrid: a bit rate instead of an error
        HAS_BALANCE = 0x400,
        IS_FIRST = 0x800, // of the blocks for the same time
        IS_LAST = 0x1000,
        IS_COPIED = 0x40000000, // both channels are the same
        IS_DSD = 0x80000000
    };

    struct NHead
    {
        quint64 size = 0; // of the whole block
        quint16 version = 0;
        quint64 start = 0;            // first sample
        std::optional<quint64> total; // samples of the file
        quint32 count = 0;            // samples in each channel
        quint32 flags = 0;
        quint32 crc = 0;

        [[nodiscard]] unsigned GetChannels() const
        {
            return (this->flags & MONO) != 0 ? 1 : 2;
        }
    };

    // A block contains more, smaller blocks.
    enum NPartKind
    {
        TERMS = 0x02,
        WEIGHTS = 0x03,
        PAST_SAMPLES = 0x04,
        SIZES = 0x05,
        PROFILE = 0x06,
        FLOAT_INFO = 0x08,
        LARGE_INFO = 0x09,
        BITS = 0x0A,
        MORE_BITS = 0x0C, // the end of long samples
        CHANNELS = 0x0D,
        DSD = 0x0E,
        WAV_HEAD = 0x21,
        WAV_TAIL = 0x22,
        OTHER_HEAD = 0x23,
        RATE = 0x27
    };
    struct NPart
    {
        quint8 kind = 0;
        QByteArray data;
    };

    NWavpackBlock() = delete;

    // Returns nullopt if no block starts here.
    [[nodiscard]] static std::optional<NHead> ReadHead(const QByteArray& data);
    [[nodiscard]] static std::vector<NPart> ReadParts(const QByteArray& block);
    // Returns the samples, for DSD one byte in each. Throws DAMAGED or CHECKSUM.
    [[nodiscard]] static NSampleSource::NSamples Unpack(const QByteArray& block);
};

}
