#include "NOpusStream.h"

namespace NoAdZip
{

namespace
{

constexpr size_t VOICE_END = 17; // the first band that a voice leaves to the spectrum
constexpr size_t BLEND_SIZE = NCeltDecoder::SHORT_SIZE;
constexpr size_t BRIDGE_SIZE = BLEND_SIZE * 2;
constexpr unsigned BRIDGE_POWER = 1;

[[nodiscard]] unsigned GetSizePower(size_t count)
{
    return static_cast<unsigned>(std::countr_zero(count / NCeltDecoder::SHORT_SIZE));
}

void AddAll(const NOpusStream::NSamples& samples, NOpusStream::NSamples& out)
{
    for(size_t channel = 0; channel < out.size(); channel++)
    {
        out[channel].insert(out[channel].end(), samples[channel].begin(), samples[channel].end());
    }
}

}

void NOpusStream::Decode(const NOpusPacket& packet, NSamples& out)
{
    for(const std::span<const quint8> frame : packet.frames)
    {
        // A frame without bytes means that there was nothing to hear.
        const NSamples samples = frame.size() <= 1 ? SkipFrame(packet.frameCount) : DecodeFrame(packet, frame);
        AddAll(samples, out);
    }
}

void NOpusStream::Skip(quint32 count, NSamples& out)
{
    AddAll(SkipFrame(count), out);
}

NOpusStream::NSamples NOpusStream::SkipFrame(quint32 count)
{
    NSamples samples;
    for(std::vector<float>& channel : samples)
    {
        channel.resize(count);
    }
    if(!this->lastMode)
    {
        return samples;
    }
    const NMode mode = this->hadBridge ? NMode::MUSIC : *this->lastMode;
    this->hadBridge = false;
    this->lastMode = mode;
    if(mode != NMode::MUSIC)
    {
        samples = this->voice.Skip(count);
    }
    if(mode != NMode::SPEECH)
    {
        const NSamples rest = this->music.Skip(count);
        for(size_t channel = 0; channel < samples.size(); channel++)
        {
            std::ranges::transform(samples[channel], rest[channel], samples[channel].begin(), std::plus());
        }
    }
    return samples;
}

NOpusStream::NSamples NOpusStream::DecodeFrame(const NOpusPacket& packet, std::span<const quint8> bytes)
{
    const NMode mode = packet.mode;
    const bool isMusic = mode == NMode::MUSIC;
    const bool wasMusic = this->lastMode == NMode::MUSIC;
    bool isChange = this->lastMode && (isMusic ? !wasMusic && !this->hadBridge : wasMusic);
    const size_t changeSize = std::min<size_t>(BRIDGE_SIZE, packet.frameCount);
    NSamples before;
    const auto endLast = [this, &before, changeSize]
    {
        const std::optional<NMode> lastMode = this->lastMode;
        const bool hadBridge = this->hadBridge;
        before = SkipFrame(static_cast<quint32>(changeSize));
        this->lastMode = lastMode;
        this->hadBridge = hadBridge;
    };
    if(isChange && isMusic)
    {
        endLast();
    }

    NOpusReader reader(bytes);
    NSamples samples;
    for(std::vector<float>& channel : samples)
    {
        channel.resize(packet.frameCount);
    }
    if(!isMusic)
    {
        if(wasMusic)
        {
            this->voice = NVoiceDecoder();
        }
        samples = this->voice.Decode(reader, { packet.speechRate, packet.channels, packet.frameCount });
    }
    const NBridge bridge = isMusic ? NBridge() : ReadBridge(reader, mode, bytes);
    isChange = isChange && !bridge.isUsed;
    if(isChange && !isMusic)
    {
        endLast();
    }
    NSamples bridgeSamples;
    if(bridge.isUsed && bridge.isAtStart)
    {
        bridgeSamples = DecodeBridge(bridge, packet);
    }
    AddMusic(reader, packet, bridge, samples);
    if(bridge.isUsed && !bridge.isAtStart)
    {
        this->music.Reset();
        bridgeSamples = DecodeBridge(bridge, packet);
        const size_t start = packet.frameCount - BLEND_SIZE;
        Blend(samples, start, bridgeSamples, BLEND_SIZE, samples, start);
    }
    const bool canBlend = packet.frameCount >= BRIDGE_SIZE;
    if(bridge.isUsed && bridge.isAtStart && (this->lastMode != NMode::SPEECH || this->hadBridge))
    {
        before = std::move(bridgeSamples);
        isChange = true;
    }
    if(isChange)
    {
        const size_t start = canBlend ? BLEND_SIZE : 0;
        for(size_t channel = 0; channel < samples.size(); channel++)
        {
            std::copy_n(before[channel].begin(), start, samples[channel].begin());
        }
        Blend(before, start, samples, start, samples, start);
    }
    this->lastMode = mode;
    this->hadBridge = bridge.isUsed && !bridge.isAtStart;
    return samples;
}

NOpusStream::NBridge NOpusStream::ReadBridge(NOpusReader& reader, NMode mode, std::span<const quint8> bytes)
{
    constexpr int LEAST_BITS = 17;
    constexpr int MIXED_BITS = 20;
    constexpr unsigned FLAG_POWER = 12;
    constexpr quint32 MAX_SIZE = 256;
    const bool isMixed = mode == NMode::MIXED;
    NBridge bridge;
    const int end = static_cast<int>(bytes.size() * 8);
    if(reader.GetPosition() + LEAST_BITS + (isMixed ? MIXED_BITS : 0) > end || (isMixed && !reader.CodeFlag(false, FLAG_POWER)))
    {
        return bridge;
    }
    bridge.isAtStart = reader.CodeFlag(false, 1);
    const size_t used = static_cast<size_t>(reader.GetPosition() + 7) / 8;
    const size_t size = isMixed ? reader.CodeNumber(0, MAX_SIZE) + 2 : bytes.size() - std::min(used, bytes.size());
    if(size > bytes.size() || static_cast<int>((bytes.size() - size) * 8) < reader.GetPosition())
    {
        return bridge;
    }
    bridge.isUsed = true;
    bridge.bytes = bytes.last(size);
    reader.Shorten(size);
    return bridge;
}

NOpusStream::NSamples NOpusStream::DecodeBridge(const NBridge& bridge, const NOpusPacket& packet)
{
    NCeltDecoder::NFrame frame;
    frame.end = packet.end;
    frame.sizePower = BRIDGE_POWER;
    frame.channels = static_cast<int>(packet.channels);
    NOpusReader reader(bridge.bytes);
    NSamples samples = this->music.Decode(reader, frame);
    return samples;
}

// Adds the spectrum of a frame.
void NOpusStream::AddMusic(NOpusReader& reader, const NOpusPacket& packet, const NBridge& bridge, NSamples& samples)
{
    NSamples sound;
    if(packet.mode != NMode::SPEECH)
    {
        if(this->lastMode && packet.mode != *this->lastMode && !this->hadBridge)
        {
            this->music.Reset();
        }
        NCeltDecoder::NFrame frame;
        frame.start = packet.mode == NMode::MIXED ? VOICE_END : 0;
        frame.end = packet.end;
        frame.sizePower = GetSizePower(packet.frameCount);
        frame.channels = static_cast<int>(packet.channels);
        sound = this->music.Decode(reader, frame);
    }
    else if(this->lastMode == NMode::MIXED && !(bridge.isUsed && bridge.isAtStart && this->hadBridge))
    {
        // The spectrum of the last frame ends.
        sound = this->music.Skip(BLEND_SIZE);
    }
    for(size_t channel = 0; channel < samples.size(); channel++)
    {
        for(size_t index = 0; index < sound[channel].size(); index++)
        {
            samples[channel][index] += sound[channel][index];
        }
    }
}

void NOpusStream::Blend(const NSamples& from, size_t fromStart, const NSamples& to, size_t toStart, NSamples& out, size_t outStart)
{
    const std::array<float, NCeltDecoder::OVERLAP>& window = NCeltDecoder::GetWindow();
    for(size_t channel = 0; channel < out.size(); channel++)
    {
        for(size_t index = 0; index < BLEND_SIZE; index++)
        {
            const float part = window[index] * window[index];
            out[channel][outStart + index] = (1 - part) * from[channel][fromStart + index] + part * to[channel][toStart + index];
        }
    }
}

}
