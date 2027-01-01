#pragma once

#include "NBandLayout.h"

namespace NoAdZip
{

// How loud the high tones of one channel are in a packet, and which of them are noise
class NBandSound final
{
public:
    static constexpr size_t TIME_COUNT = 16; // steps of a packet that borders can have
    static constexpr size_t MAX_SPANS = 5;
    static constexpr size_t MAX_NOISE_SPANS = 2;
    static constexpr size_t MAX_LATE = 3; // steps that a packet can reach into the next one

    // The times of a packet with the same loudness
    struct NGrid
    {
        size_t count = 0;
        std::array<size_t, MAX_SPANS + 1> borders{};
        std::array<bool, MAX_SPANS> isFine{};
        size_t noiseCount = 0;
        std::array<size_t, MAX_NOISE_SPANS + 1> noiseBorders{};
        std::optional<size_t> hit; // the span where a loud sound starts

        void Read(NBitSpan& bits);
    };
    enum NFlatness : quint8
    {
        OFF = 0,
        LOW,
        MEDIUM,
        HIGH
    };
    template <typename T>
    using NBandValues = std::array<T, NBandLayout::MAX_COUNT>;
    using NNoiseValues = std::array<int, NBandLayout::MAX_NOISE_PARTS>;

    // Keeps what the next packet needs, before the next one is read.
    void StartPacket();
    void ReadDirections(NBitSpan& bits);
    void ReadFlatness(NBitSpan& bits, const NBandLayout& layout);
    // isBalance: how the sound is shared by two channels
    void ReadLevels(NBitSpan& bits, const NBandLayout& layout, bool isCoarse, bool isBalance);
    void ReadNoise(NBitSpan& bits, const NBandLayout& layout, bool isBalance);
    void ReadTones(NBitSpan& bits, const NBandLayout& layout);
    // Turns the numbers into loudness.
    void SetValues(bool isCoarse);
    // The same for two channels that share their numbers
    static void SetValues(NBandSound& left, NBandSound& right, bool isCoarse);

    NGrid grid;
    std::array<NFlatness, NBandLayout::MAX_NOISE_PARTS> flatness{};
    NBandValues<bool> hasTone{};
    std::array<NBandValues<float>, MAX_SPANS> levels{};
    std::array<std::array<float, NBandLayout::MAX_NOISE_PARTS>, MAX_NOISE_SPANS> noise{};

private:
    std::array<bool, MAX_SPANS> isTime{}; // the numbers are differences to the span before
    std::array<bool, MAX_NOISE_SPANS> isNoiseTime{};
    std::array<NBandValues<int>, MAX_SPANS> levelNumbers{};
    std::array<NNoiseValues, MAX_NOISE_SPANS> noiseNumbers{};
    // Of the packet before
    NBandValues<int> lastLevels{};
    NNoiseValues lastNoise{};
    bool wasFine = false;
};

}
