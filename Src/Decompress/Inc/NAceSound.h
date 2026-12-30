#pragma once

#include "NAceCodes.h"
#include "NAceMode.h"

namespace NoAdZip
{

// The sound modes of ACE 2: each channel guesses its next byte, and the data holds the differences.
class NAceSound final
{
public:
    explicit NAceSound(NAceModeKind kind);

    // Starts at the first channel again. Every mode change does this.
    void Restart();
    // Appends up to count bytes. Returns the next mode if the sound ends before.
    [[nodiscard]] std::optional<NAceMode> Decode(NMsbBitReader& reader, std::vector<quint8>& out, size_t count);

private:
    static constexpr size_t MODELS = 3; // for each channel
    static constexpr size_t MAX_CHANNELS = 3;
    static constexpr size_t STEPS = 4; // of the pattern of channels

    enum class NState
    {
        NORMAL,
        AFTER_ZEROS,
        ZEROS
    };

    struct NChannel
    {
        std::array<int, 2> costs{};
        std::array<int, 2> oldCosts{};
        std::array<int, 4> differences{};
        std::array<int, 4> weights{};
        std::array<int, 9> errors{};
        quint32 byteCount = 0;
        int lastSample = 0;
        int average = 0;
        bool isLoud = false;
        NState state = NState::NORMAL;
        quint32 zerosLeft = 0;

        [[nodiscard]] int Guess() const;
        void Learn(int sample);
        void AdjustWeights();
    };

    [[nodiscard]] quint32 ReadSymbol(NMsbBitReader& reader, size_t channel);
    // Returns nullopt if a new mode follows.
    [[nodiscard]] std::optional<quint32> ReadDifference(NMsbBitReader& reader, size_t channel);

    std::array<quint8, STEPS> pattern{};
    size_t channelCount = 1;
    size_t step = 0;
    std::array<NChannel, MAX_CHANNELS> channels{};
    std::array<NAceCodes, MAX_CHANNELS * MODELS> codes{};
    quint32 blockLeft = 0; // symbols
};

}
