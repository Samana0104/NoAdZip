#pragma once

#include "NCeltBands.h"
#include "NCeltLevels.h"

namespace NoAdZip
{

class NOpusWriter;

// Packs one or two channels into frames of Opus with 20 milliseconds each. It only uses the part for music.
class NCeltPacker final
{
public:
    static constexpr size_t FRAME_SIZE = 960;
    static constexpr size_t OVERLAP = 120; // samples of the next frame that a frame needs
    static constexpr size_t BEFORE = 1;    // samples of the last one

    // bitrate: bits for each second
    NCeltPacker(size_t channels, int bitrate);

    // sound: for each channel the samples of the frame, and the ones around it. Returns the bytes of the frame.
    [[nodiscard]] std::vector<quint8> Pack(const std::array<std::vector<float>, 2>& sound);

private:
    using NValues = NCeltLevels::NValues;
    using NSpectra = std::array<std::vector<float>, 2>;

    // The spectrum of a frame, and how loud its bands are
    struct NSpectrum
    {
        NSpectra values;
        NValues sizes{};
        NValues levels{}; // as logarithms
    };

    [[nodiscard]] NSpectrum MakeSpectrum(const NSpectra& filtered, bool isTransient) const;
    [[nodiscard]] NValues AddLastErrors(const NValues& newLevels) const;
    void CodeLevels(NOpusWriter& coder, const NCeltLevels::NWish& wish);
    [[nodiscard]] float FindLoudness(const NValues& newLevels, bool isTransient);
    [[nodiscard]] int FindSize(int boostBits, float depth, float strength, float loudness) const;

    size_t channels;
    int bitrate;
    int bareRate; // without what the small numbers of each frame need

    NCeltLevels levels;
    NValues errors{}; // what the steps of the last levels have left out
    bool isFirst = true;
    int spreadAverage = 256;
    NCeltBands::NSpread spread = NCeltBands::NSpread::NORMAL;
    size_t intensity = 0;
    size_t lastEnd = 0;
    float saving = 0;
    float averageLoudness = 0;
    int suddenCount = 0; // frames with short blocks, one after another
    quint32 seed = 0;
};

}
