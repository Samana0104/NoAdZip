#include "NAacSound.h"

#include "NAacDecoder.h"
#include "NArchiveError.h"
#include "NPacketSound.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 MAX_PACKET_SIZE = 64 * 1024;

}

NSound NAacSound::Make(const NFileReaderPtr& file, const NAacSetup& setup, std::vector<NExtent> packets, const NRange& range)
{
    constexpr size_t FIRST_PACKETS = 8;     // that are searched for what the setup does not say
    constexpr size_t STEREO_PACKETS = 1024; // that are searched for stereo, which can start late
    const auto findOutput = [&file, &setup, &packets](size_t count)
    {
        std::vector<QByteArray> first;
        for(const NExtent& packet : std::span(packets).first(std::min(packets.size(), count)))
        {
            first.push_back(file->ReadBlock(packet.offset, std::min(packet.size, MAX_PACKET_SIZE)));
        }
        NAacDecoder::NOutput found = NAacDecoder::FindOutput(setup, first);
        return found;
    };
    NAacDecoder::NOutput output = findOutput(FIRST_PACKETS);
    if(output.setup.channelCount == 1 && output.hasReplication && !output.hasStereoParts)
    {
        output = findOutput(STEREO_PACKETS);
    }
    if(output.setup.channelCount == 0)
    {
        ThrowDamaged();
    }
    NPacketSound sound;
    sound.format = output.GetFormat();
    sound.counts.assign(packets.size(), output.GetCount());
    const auto convert = [&range, rate = sound.format.rate](quint64 units)
    {
        return range.units == 0 || range.units == rate ? units : static_cast<quint64>(std::llround(static_cast<double>(units) * rate / range.units));
    };
    sound.skip = convert(range.skip);
    sound.count = range.count ? convert(*range.count) : std::numeric_limits<quint64>::max();
    sound.makeDecoder = [output]
    {
        NPacketDecoderPtr decoder = std::make_unique<NAacDecoder>(output);
        return decoder;
    };
    const auto shared = std::make_shared<const std::vector<NExtent>>(std::move(packets));
    sound.read = [file, shared](size_t index)
    {
        const NExtent& packet = (*shared)[index];
        const QByteArray data = file->ReadBlock(packet.offset, std::min(packet.size, MAX_PACKET_SIZE));
        return data;
    };
    const bool isAlone = !output.hasReplication && setup.profile == NAacSetup::LOW; // Each packet only needs the one before it.
    if(isAlone)
    {
        sound.findStart = [](size_t index)
        {
            return index - std::min<size_t>(index, 1);
        };
    }
    NSound made = NPacketSound::MakeSound(std::move(sound));
    return made;
}

}
