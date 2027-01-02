#pragma once

#include <QByteArray>

namespace NoAdZip
{

// What a file with HCA says about its sound, a codec in games with tools from CRI
struct NHcaHead
{
    enum class NRole : quint8
    {
        ALONE,
        FIRST, // has the high tones of both channels
        SECOND
    };

    static constexpr size_t PART_COUNT = 8;  // in a frame
    static constexpr size_t PART_SIZE = 128; // samples, and values of a spectrum
    static constexpr quint32 FRAME_COUNT = PART_COUNT * PART_SIZE;
    static constexpr quint16 VERSION_2 = 0x0200;
    static constexpr quint16 CIPHER_KEY = 56; // the kind of cipher that needs a key

    quint16 version = 0;
    size_t size = 0; // of the head in the file
    unsigned channels = 0;
    quint32 rate = 0;
    quint32 frames = 0;
    quint32 skip = 0; // samples at the start that are not a part of the sound
    quint32 padding = 0;
    size_t frameSize = 0;  // in bytes
    unsigned minSteps = 1; // the finest and the coarsest way to store a value
    unsigned maxSteps = 15;
    size_t totalBands = 0;
    size_t baseBands = 0;   // are stored for each channel
    size_t stereoBands = 0; // are stored once for two channels
    size_t groupSize = 0;   // bands that only have a common size, and are copies of lower ones
    size_t groupCount = 0;
    bool isMixed = false;  // pairs of channels are stored as their sum and their difference
    bool hasCurve = false; // the files of the first version, which also use how well ears hear a tone
    quint16 cipher = 0;
    std::vector<NRole> roles; // of the channels

    // Returns nothing if this is not such a file. Throws DAMAGED, or UNSUPPORTED.
    [[nodiscard]] static std::optional<NHcaHead> Read(const QByteArray& data);
    // The size of the head of a file that starts with these bytes, or 0
    [[nodiscard]] static size_t GetSize(const QByteArray& start);
    // The checksum over data with its checksum at the end is 0.
    [[nodiscard]] static quint16 GetChecksum(std::span<const quint8> data);

private:
    void SetRoles(unsigned tracks, unsigned layout);
};

}
