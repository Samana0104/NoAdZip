#pragma once

#include <QtTypes>

namespace NoAdZip
{

// A packet of Opus. It holds some frames of the same kind.
struct NOpusPacket
{
    enum class NMode : quint8
    {
        SPEECH, // only a voice
        MIXED,  // a voice, and a spectrum for the high tones
        MUSIC   // only a spectrum
    };

    static constexpr quint32 RATE = 48000;
    static constexpr size_t MAX_FRAME_SIZE = 1275; // bytes

    NMode mode = NMode::MUSIC;
    quint32 speechRate = 0; // of the samples that the voice has
    size_t end = 0;         // of the bands in the spectrum
    quint32 frameCount = 0; // samples of each frame
    unsigned channels = 1;
    std::vector<std::span<const quint8>> frames;
    size_t size = 0; // what was read

    // hasSize: the packet says where it ends, because others follow. Returns nothing if it is damaged.
    [[nodiscard]] static std::optional<NOpusPacket> Read(std::span<const quint8> data, bool hasSize);
    // The samples of a packet that starts with these bytes. 0 if it is damaged
    [[nodiscard]] static quint32 GetCount(quint8 head, quint8 next);

private:
    void ReadHead(quint8 head);
};

}
