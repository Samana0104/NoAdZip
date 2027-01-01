#include "NArchiveError.h"
#include "NFuzzInput.h"
#include "NOpusDecoder.h"

using namespace NoAdZip;

// The number of channels, then the packets with their sizes in front
extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    constexpr size_t MAX_SAMPLES = 1024 * 1024;
    NFuzzInput input(data, size);
    const quint8 channels = static_cast<quint8>(1 + input.TakeByte() % 2);
    const std::array<quint8, 19> head{ 'O', 'p', 'u', 's', 'H', 'e', 'a', 'd', 1, channels };
    try
    {
        const std::optional<NOpusDecoder::NHead> settings = NOpusDecoder::NHead::Read(head);
        NOpusDecoder decoder(settings.value());
        NSampleSource::NSamples samples;
        while(input.GetLeft() > 0 && samples.size() < MAX_SAMPLES)
        {
            std::vector<quint8> packet(std::min<size_t>(input.TakeByte(), input.GetLeft()));
            std::ranges::generate(packet, [&input]
                                  {
                                      return input.TakeByte();
                                  });
            decoder.Decode(packet, samples);
        }
    }
    catch(const NArchiveError&)
    {
        // A damaged packet
    }
    return 0;
}
