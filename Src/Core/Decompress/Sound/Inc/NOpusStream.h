#pragma once

#include "NCeltDecoder.h"
#include "NOpusPacket.h"
#include "NOpusReader.h"
#include "NVoiceDecoder.h"

namespace NoAdZip
{

// A stream of Opus with one or two channels. It changes between voices and music whenever it wants.
class NOpusStream final
{
public:
    using NSamples = NCeltDecoder::NSamples;

    // Appends the samples of both channels. They are the same if the packet has only one.
    void Decode(const NOpusPacket& packet, NSamples& out);
    // For a packet that is damaged
    void Skip(quint32 count, NSamples& out);

private:
    using NMode = NOpusPacket::NMode;

    // A short piece of music at the end of a frame, so that a change between both parts is not heard.
    struct NBridge
    {
        bool isUsed = false;
        bool isAtStart = false;
        std::span<const quint8> bytes;
    };

    [[nodiscard]] NSamples DecodeFrame(const NOpusPacket& packet, std::span<const quint8> bytes);
    [[nodiscard]] NSamples SkipFrame(quint32 count);
    [[nodiscard]] static NBridge ReadBridge(NOpusReader& reader, NMode mode, std::span<const quint8> bytes);
    [[nodiscard]] NSamples DecodeBridge(const NBridge& bridge, const NOpusPacket& packet);
    void AddMusic(NOpusReader& reader, const NOpusPacket& packet, const NBridge& bridge, NSamples& samples);
    // Changes from one sound to another at a place of the second one.
    static void Blend(const NSamples& from, size_t fromStart, const NSamples& to, size_t toStart, NSamples& out, size_t outStart);

    NCeltDecoder music;
    NVoiceDecoder voice;
    std::optional<NMode> lastMode;
    bool hadBridge = false; // The last frame ended with music.
};

}
