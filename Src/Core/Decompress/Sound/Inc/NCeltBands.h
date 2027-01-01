#pragma once

#include "NCeltBudget.h"

namespace NoAdZip
{

// The shapes of the bands in a packet of Opus. A band is cut in halves until its values can be stored with one code. What gets no
// bits is filled with lower tones or noise. A writer derives from this, and only adds how it chooses the numbers.
class NCeltBands
{
public:
    static constexpr size_t BAND_COUNT = NCeltBudget::BAND_COUNT;

    // How much the pulses are spread out, so that few of them do not sound like tones
    enum class NSpread : quint8
    {
        NONE,
        LIGHT,
        NORMAL,
        STRONG
    };
    struct NFrame : NCeltBudget::NFrame
    {
        size_t blockCount = 1; // 1, or 2 to the power of sizePower for short blocks
        NSpread spread = NSpread::NORMAL;
        // For each band: above 0 if it has a better resolution of the tones, and below 0 for a better one of the time
        NCeltBudget::NValues resolutions{};
        int total = 0; // parts of bits up to the end of the shapes
    };
    // The parts of each block that have got something, for both channels
    using NMasks = std::array<std::array<quint8, 2>, BAND_COUNT>;

    explicit NCeltBands(NOpusCoder& coder);
    NCeltBands(const NCeltBands&) = delete;
    NCeltBands& operator=(const NCeltBands&) = delete;
    virtual ~NCeltBands() = default;

    // left, right: the spectra of both channels, where the squares of each band add up to 1. right is empty if there is only one.
    // A writer leaves other values there.
    NMasks Code(const NFrame& frame, const NCeltBudget& budget, std::span<float> left, std::span<float> right, quint32& seed);

    // The resolutions of all bands. wanted: for each band, whether it differs from the usual one. isOther: takes the other pair of
    // resolutions. Both are only for writers. isTransient: with short blocks
    static void CodeResolutions(NOpusCoder& coder, const NCeltBudget::NFrame& frame, bool isTransient, const std::array<bool, BAND_COUNT>& wanted, bool isOther, NCeltBudget::NValues& resolutions);

    // One of the resolutions that a band can have. isChanged: not the usual one
    [[nodiscard]] static int GetResolution(unsigned sizePower, bool isTransient, bool isOther, bool isChanged);
    // Turns pairs of values into their sum and their difference. This trades the resolution of tones for the one of time.
    static void Cross(std::span<float> values, size_t stride);

    // Each band has its own loudness, and the noise has to have the same.
    static void SetSize(std::span<float> values, float size);
    [[nodiscard]] static quint32 GetNextSeed(quint32 seed);

protected:
    static constexpr int FULL_ANGLE = 16384; // 90 degrees

    // For writers: the best pulses for a shape. Their sizes have to add up to the sum.
    virtual void FindPulses(std::span<const float> shape, int sum, std::span<int> pulses) const;
    // For writers: how loud the second half is against the first one, as an angle. Halves of a stereo band are both channels.
    [[nodiscard]] virtual int FindAngle(std::span<const float> first, std::span<const float> second, bool isStereo) const;
    // For writers: puts both channels into the first one, as loud as they are in this band.
    virtual void Join(std::span<float> left, std::span<const float> right, size_t band) const;

    [[nodiscard]] static int GetCosine(int angle);

private:
    // How a band is cut in two
    struct NCut
    {
        int angle = 0;
        float first = 0; // the sizes of both parts
        float second = 0;
        int difference = 0; // parts of bits that the first one should get more
        int used = 0;
        bool isTurned = false; // The second channel has the other sign.
    };

    [[nodiscard]] NCut CodeCut(std::span<float> first, std::span<float> second, int& bits, size_t blocks, size_t allBlocks, int sizePower, bool isStereo, quint32& mask);
    [[nodiscard]] quint32 CodeAngle(int angle, int steps, size_t size, bool hasBlocks, bool isStereo);
    quint32 CodeSingle(std::span<float> left, std::span<float> right, std::span<float> out);
    quint32 CodePart(std::span<float> values, int bits, size_t blocks, std::span<const float> lower, int sizePower, float size, quint32 mask);
    quint32 CodeBand(std::span<float> values, int bits, size_t blocks, std::span<const float> lower, std::span<float> out, float size, quint32 mask);
    quint32 CodePair(std::span<float> left, std::span<float> right, int bits, size_t blocks, std::span<const float> lower, std::span<float> out, quint32 mask);
    quint32 CodeShape(std::span<float> values, int sum, size_t blocks, float size);
    quint32 Fill(std::span<float> values, size_t blocks, std::span<const float> lower, float size, quint32 mask);

    NOpusCoder* coder;
    NFrame frame;
    size_t band = 0;
    size_t intensity = 0;
    int left = 0; // parts of bits
    quint32 seed = 0;
};

}
