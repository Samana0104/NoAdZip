#pragma once

#include <QtTypes>

namespace NoAdZip
{

// The start of each frame of MP1, MP2, and MP3
struct NMpegHead
{
    static constexpr size_t SIZE = 4;
    static constexpr size_t CRC_SIZE = 2;
    static constexpr size_t MAX_FRAME_SIZE = 2881;
    static constexpr size_t SLOTS_IN_GRANULE = 18; // samples of each band
    static constexpr size_t BAND_COUNT = 32;
    static constexpr size_t GRANULE_SIZE = BAND_COUNT * SLOTS_IN_GRANULE;

    enum NMode : quint8
    {
        STEREO = 0,
        JOINT = 1,
        DUAL = 2,
        MONO = 3
    };

    quint8 version = 1; // 1, 2, or 3 for the unofficial 2.5
    quint8 layer = 3;
    bool hasCrc = false;
    quint8 bitrateIndex = 0;
    quint8 rateIndex = 0;
    bool hasPadding = false;
    NMode mode = STEREO;
    quint8 modeDetails = 0; // of joint stereo

    // Returns nullopt if no frame starts here. Frames without a bit rate are not known.
    [[nodiscard]] static std::optional<NMpegHead> Read(std::span<const quint8> data);
    [[nodiscard]] std::array<quint8, SIZE> Store() const;
    // Returns nullopt if the version does not know this rate.
    [[nodiscard]] static std::optional<NMpegHead> Find(quint32 rate);

    [[nodiscard]] quint32 GetRate() const;
    [[nodiscard]] quint32 GetBitrate() const;  // in 1000 bits
    [[nodiscard]] size_t GetFrameSize() const; // in bytes, with the head
    [[nodiscard]] quint32 GetCount() const;    // samples of each channel
    [[nodiscard]] unsigned GetChannels() const;
    [[nodiscard]] size_t GetGranules() const;
    [[nodiscard]] size_t GetSideSize() const;   // of what comes before the sound in MP3
    [[nodiscard]] size_t GetTableIndex() const; // in the tables of bands
    [[nodiscard]] bool IsSameStream(const NMpegHead& other) const;
};

}
