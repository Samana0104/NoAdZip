#include "NOpusPacker.h"

#include "NByteBuilder.h"
#include "NCeltPacker.h"

namespace NoAdZip
{

namespace
{

static_assert(NOpusPacker::FRAME_SIZE == NCeltPacker::FRAME_SIZE && NOpusPacker::BEFORE == NCeltPacker::BEFORE && NOpusPacker::AFTER == NCeltPacker::OVERLAP);

constexpr quint8 MUSIC = 0xF8; // 20 milliseconds with all tones
constexpr quint8 STEREO_FLAG = 4;

void AddSize(size_t size, std::vector<quint8>& out)
{
    constexpr size_t LARGE = 252;
    const size_t first = size < LARGE ? size : LARGE + size % 4;
    out.push_back(static_cast<quint8>(first));
    if(size >= LARGE)
    {
        out.push_back(static_cast<quint8>((size - first) / 4));
    }
}

}

NOpusPacker::NOpusPacker(std::vector<size_t> order, quint32 rate, quint32 bitrate)
    : order(std::move(order))
    , rate(rate)
{
    // How the channels are shared out to the streams. The ones with two channels come first.
    struct NLayout
    {
        size_t pairs;
        std::vector<quint8> places;
    };
    static const std::array<NLayout, 9> LAYOUTS{ { { 0, {} }, { 0, { 0 } }, { 1, { 0, 1 } }, { 1, { 0, 2, 1 } }, { 2, { 0, 1, 2, 3 } }, { 2, { 0, 4, 1, 2, 3 } }, { 2, { 0, 4, 1, 2, 3, 5 } }, { 2, { 0, 4, 1, 2, 3, 5, 6 } }, { 3, { 0, 6, 1, 2, 3, 4, 5, 7 } } } };
    constexpr double PAIR_PART = 1.8;
    constexpr double DEEP_PART = 0.2;
    constexpr size_t FIRST_DEEP = 6; // With so many channels, the last one only has deep tones.
    constexpr int THOUSAND = 1000;
    const size_t channels = this->order.size();
    const NLayout& layout = LAYOUTS[channels];
    this->places = layout.places;
    this->pairCount = layout.pairs;
    this->streams.resize(channels - layout.pairs);
    std::vector<double> parts(this->streams.size(), 1);
    for(size_t index = 0; index < layout.pairs; index++)
    {
        this->streams[index].channels.resize(2);
        parts[index] = PAIR_PART;
    }
    for(size_t channel = 0; channel < channels; channel++)
    {
        const size_t source = static_cast<size_t>(std::ranges::find(this->order, channel) - this->order.begin());
        const size_t place = this->places[channel];
        if(place < 2 * layout.pairs)
        {
            this->streams[place / 2].channels[place % 2] = source;
        }
        else
        {
            this->streams[place - layout.pairs].channels = { source };
        }
    }
    if(channels >= FIRST_DEEP)
    {
        parts.back() = DEEP_PART;
    }
    const double sum = std::accumulate(parts.begin(), parts.end(), 0.0);
    for(size_t index = 0; index < parts.size(); index++)
    {
        this->streams[index].bitrate = static_cast<int>(bitrate * THOUSAND * parts[index] / sum);
    }
}

std::vector<quint8> NOpusPacker::MakeHead() const
{
    NByteBuilder head;
    head.AddBytes(QByteArrayLiteral("OpusHead"));
    head.AddLe(quint8{ 1 });
    head.AddLe(static_cast<quint8>(this->order.size()));
    head.AddLe(static_cast<quint16>(LEAD));
    head.AddLe(this->rate);
    head.AddLe(quint16{ 0 }); // no gain
    const bool isSimple = this->order.size() <= 2;
    head.AddLe(static_cast<quint8>(isSimple ? 0 : 1));
    if(!isSimple)
    {
        head.AddLe(static_cast<quint8>(this->streams.size()));
        head.AddLe(static_cast<quint8>(this->pairCount));
        head.AddBytes(this->places);
    }
    return head.GetBytes();
}

std::vector<std::vector<quint8>> NOpusPacker::Pack(std::span<const float> samples, size_t frameCount) const
{
    const size_t channels = this->order.size();
    std::vector<std::vector<quint8>> packets(frameCount);
    for(size_t index = 0; index < this->streams.size(); index++)
    {
        const NStream& stream = this->streams[index];
        const bool isLast = index + 1 == this->streams.size();
        NCeltPacker packer(stream.channels.size(), stream.bitrate);
        std::array<std::vector<float>, 2> sound;
        for(size_t frame = 0; frame < frameCount; frame++)
        {
            for(size_t channel = 0; channel < stream.channels.size(); channel++)
            {
                sound[channel].resize(BEFORE + FRAME_SIZE + AFTER);
                for(size_t place = 0; place < sound[channel].size(); place++)
                {
                    sound[channel][place] = samples[(frame * FRAME_SIZE + place) * channels + stream.channels[channel]];
                }
            }
            const std::vector<quint8> bytes = packer.Pack(sound);
            std::vector<quint8>& packet = packets[frame];
            packet.push_back(static_cast<quint8>(MUSIC | (stream.channels.size() == 2 ? STEREO_FLAG : 0)));
            if(!isLast)
            {
                AddSize(bytes.size(), packet);
            }
            packet.insert(packet.end(), bytes.begin(), bytes.end());
        }
    }
    return packets;
}

}
