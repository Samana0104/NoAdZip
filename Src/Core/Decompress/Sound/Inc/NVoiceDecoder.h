#pragma once

#include "NVoiceChannel.h"
#include "NVoiceResampler.h"

namespace NoAdZip
{

// Unpacks the part of Opus that stores a voice. The second of two channels is stored as what differs from the middle.
class NVoiceDecoder final
{
public:
    static constexpr size_t MAX_CHANNELS = 2;

    struct NFrame
    {
        quint32 rate = 16000; // 8000, 12000, or 16000
        size_t channels = 1;
        quint32 count = 960; // samples with the rate 48000
    };
    using NSamples = std::array<std::vector<float>, MAX_CHANNELS>;

    // Returns the samples of both channels with the rate 48000, where 1 is the loudest.
    [[nodiscard]] NSamples Decode(NOpusCoder& coder, const NFrame& frame);
    // For a packet that is missing: lets the sound end.
    [[nodiscard]] NSamples Skip(quint32 count);

private:
    // How the second channel comes from the first one
    using NSideFilter = std::array<qint32, 2>;

    static constexpr size_t MAX_FRAMES = 3;

    // What the packet says about all its frames first
    struct NHead
    {
        std::array<std::array<bool, MAX_FRAMES>, MAX_CHANNELS> hasVoice{};
        std::array<std::array<bool, MAX_FRAMES>, MAX_CHANNELS> hasCopy{}; // of the packet before
    };

    void SetFrame(const NFrame& frame);
    [[nodiscard]] static NHead ReadHead(NOpusCoder& coder, size_t channelCount, size_t frameCount);
    void SkipCopies(NOpusCoder& coder, const NHead& head, size_t frameCount);
    [[nodiscard]] static NSideFilter ReadSideFilter(NOpusCoder& coder);
    void Split(std::vector<qint16>& middle, std::vector<qint16>& side, const NSideFilter& filter);
    void AddSamples(std::array<std::vector<qint16>, MAX_CHANNELS>& sound, NSamples& out);

    std::array<NVoiceChannel, MAX_CHANNELS> channels;
    std::array<NVoiceResampler, MAX_CHANNELS> resamplers;
    std::array<std::array<qint16, 2>, MAX_CHANNELS> last{}; // the last samples of the middle and the side
    NSideFilter sideFilter{};
    NFrame frame;
    size_t partCount = 0; // of a frame. 0 before the first one
    bool hadSide = true;
    bool isMixing = false; // There were two channels, and now there is one.
};

}
