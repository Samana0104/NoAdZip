#pragma once

#include "NCeltBands.h"
#include "NCeltLevels.h"

namespace NoAdZip
{

class NCosineTransform;

// Unpacks the part of Opus that stores a spectrum. It is used for music, and for the high tones of speech. The rate is always 48000.
class NCeltDecoder final
{
public:
    static constexpr size_t SHORT_SIZE = 120; // samples of the shortest block
    static constexpr size_t OVERLAP = 120;
    static constexpr size_t MAX_CHANNELS = 2;

    // start, end: the bands that the packet has. channels: in the packet. The sound always gets two
    struct NFrame : NCeltBudget::NFrame
    {
    };
    using NSamples = std::array<std::vector<float>, MAX_CHANNELS>;

    NCeltDecoder();

    // Returns the samples of both channels, where 1 is the loudest.
    [[nodiscard]] NSamples Decode(NOpusCoder& coder, const NFrame& frame);
    // For a packet that is missing: lets the sound end. size: samples
    [[nodiscard]] NSamples Skip(size_t size);
    // Forgets the packets before.
    void Reset();

    // For blocks that are larger than the shortest ones by 2 to the power of this
    [[nodiscard]] static const NCosineTransform& GetTransform(unsigned sizePower);
    // The slope between two blocks
    [[nodiscard]] static const std::array<float, OVERLAP>& GetWindow();

    // Makes an echo of a tone louder, which hides noise between its waves.
    struct NEcho
    {
        static constexpr size_t MIN_DISTANCE = 15;
        static constexpr size_t MAX_DISTANCE = 1024;

        size_t distance = 0; // samples between the waves
        float gain = 0;
        size_t shape = 0; // of the filter, from 0 to 2
    };
    // Changes the samples at the end of a list from first on. old: changes into the new one during the first samples
    static void AddEcho(std::vector<float>& samples, size_t first, size_t count, const NEcho& old, const NEcho& echo);

private:
    // The state of one channel
    struct NChannel
    {
        std::vector<float> before;         // the last samples, which the echo needs
        std::array<float, OVERLAP> rest{}; // of the last block
        float last = 0;                    // for the filter at the end
    };

    void Fill(const NFrame& frame, std::span<float> values, size_t band, size_t channel, quint32 mask, int bits);
    [[nodiscard]] std::vector<float> MakeSpectrum(const NFrame& frame, std::span<const float> shapes, size_t channel) const;
    void AddBlocks(NChannel& channel, std::span<const float> spectrum, size_t blockCount, std::vector<float>& out) const;
    void Finish(const NFrame& frame, bool isTransient);
    [[nodiscard]] std::vector<float> Flatten(NChannel& channel, std::vector<float>& samples, size_t size) const;

    std::array<NChannel, MAX_CHANNELS> channels;
    NCeltLevels levels;
    NCeltLevels::NValues lastLevels;  // of the packet before
    NCeltLevels::NValues olderLevels; // and the one before it
    std::array<NEcho, 2> echoes;      // of the last two blocks
    quint32 seed = 0;
};

}
