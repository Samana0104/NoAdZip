#pragma once

#include "NMsbBitReader.h"
#include "NSampleSource.h"

namespace NoAdZip
{

// Unpacks one frame of FLAC, which holds a few thousand samples of each channel.
class NFlacFrame final
{
public:
    static constexpr unsigned MAX_CHANNELS = 8;

    struct NHead
    {
        size_t count = 0; // of samples in each channel
        unsigned channels = 0;
        unsigned bits = 0;       // 0 if only the start of the file knows
        quint64 number = 0;      // of the frame, or of the first sample
        bool isVariable = false; // number counts samples, because the frames have different sizes
        quint32 layout = 0;      // how two channels depend on each other
    };

    // The checksums of the head, and of the whole frame
    [[nodiscard]] static quint8 GetHeadCrc(std::span<const quint8> data);
    [[nodiscard]] static quint16 GetCrc(std::span<const quint8> data);
    // Reads the start of a frame, with its checksum. Returns nullopt if there is none.
    [[nodiscard]] static std::optional<NHead> ReadHead(NMsbBitReader& bits);
    // Reads what comes after the head, up to the checksum at the end. Appends the samples to out. Throws DAMAGED.
    // fileBits: the size of a sample, if the head has none
    void ReadBody(NMsbBitReader& bits, const NHead& head, unsigned fileBits, NSampleSource::NSamples& out);

private:
    std::array<std::vector<qint64>, MAX_CHANNELS> channels;
};

}
