#include "NOpusDecoder.h"

#include "NVorbisDecoder.h"

namespace NoAdZip
{

std::optional<NOpusDecoder::NHead> NOpusDecoder::NHead::Read(std::span<const quint8> packet)
{
    constexpr size_t VERSION = 8;
    constexpr size_t CHANNELS = 9;
    constexpr size_t SKIP = 10;
    constexpr size_t GAIN = 16;
    constexpr size_t FAMILY = 18;
    constexpr size_t STREAMS = 19;
    constexpr size_t PLACES = 21;
    constexpr quint8 SPEAKERS = 1;
    constexpr size_t MAX_SPEAKERS = 8;
    constexpr double GAIN_STEPS = 20 * 256;
    if(packet.size() < STREAMS || packet[VERSION] >> 4 != 0)
    {
        return std::nullopt;
    }
    NHead head;
    head.channels = packet[CHANNELS];
    head.skip = qFromLittleEndian<quint16>(packet.data() + SKIP);
    head.gain = static_cast<float>(std::pow(10.0, qFromLittleEndian<qint16>(packet.data() + GAIN) / GAIN_STEPS));
    const quint8 family = packet[FAMILY];
    if(head.channels == 0 || (family == 0 && head.channels > 2) || (family == SPEAKERS && head.channels > MAX_SPEAKERS))
    {
        return std::nullopt;
    }
    if(family == 0)
    {
        head.pairCount = head.channels - 1;
        head.places = head.channels == 1 ? std::vector<quint8>{ 0 } : std::vector<quint8>{ 0, 1 };
        return head;
    }
    if(packet.size() < PLACES + head.channels)
    {
        return std::nullopt;
    }
    head.hasSpeakers = family == SPEAKERS;
    head.streamCount = packet[STREAMS];
    head.pairCount = packet[STREAMS + 1];
    const std::span<const quint8> places = packet.subspan(PLACES, head.channels);
    head.places.assign(places.begin(), places.end());
    const bool isValid = std::ranges::all_of(places, [&head](quint8 place)
                                             {
                                                 return place == SILENT || place < head.streamCount + head.pairCount;
                                             });
    return isValid && head.streamCount > 0 && head.pairCount <= head.streamCount ? std::optional(head) : std::nullopt;
}

NOpusDecoder::NOpusDecoder(NHead head)
    : head(std::move(head))
    , order(NVorbisDecoder::GetOrder(this->head.channels))
    , streams(this->head.streamCount)
{
    if(!this->head.hasSpeakers)
    {
        std::iota(this->order.begin(), this->order.end(), size_t{ 0 });
    }
}

void NOpusDecoder::Decode(std::span<const quint8> packet, NSampleSource::NSamples& out)
{
    constexpr float LOWEST = -32768;
    constexpr float HIGHEST = 32767;
    const quint32 count = packet.empty() ? 0 : NOpusPacket::GetCount(packet[0], packet.size() < 2 ? quint8{ 0 } : packet[1]);
    if(count == 0)
    {
        return;
    }
    std::vector<NOpusStream::NSamples> sounds(this->streams.size());
    std::span<const quint8> rest = packet;
    for(size_t index = 0; index < this->streams.size(); index++)
    {
        const bool isLast = index + 1 == this->streams.size();
        const std::optional<NOpusPacket> part = NOpusPacket::Read(rest, !isLast);
        if(part && part->frameCount * part->frames.size() == count)
        {
            this->streams[index].Decode(*part, sounds[index]);
            rest = rest.subspan(part->size);
        }
        else
        {
            this->streams[index].Skip(count, sounds[index]);
            rest = {};
        }
        if(index >= this->head.pairCount)
        {
            // Only one channel is wanted. Both are the same, if the packet has one.
            std::ranges::transform(sounds[index][0], sounds[index][1], sounds[index][0].begin(), [](float left, float right)
                                   {
                                       return (left + right) / 2;
                                   });
        }
    }
    for(size_t index = 0; index < count; index++)
    {
        for(const size_t channel : this->order)
        {
            const size_t place = this->head.places[channel];
            const bool isPair = place < 2 * this->head.pairCount;
            const float value = place == NHead::SILENT ? 0 : isPair ? sounds[place / 2][place % 2][index]
                                                                    : sounds[place - this->head.pairCount][0][index];
            out.push_back(static_cast<qint32>(std::lrint(std::clamp(value * this->head.gain * (HIGHEST + 1), LOWEST, HIGHEST))));
        }
    }
}

}
