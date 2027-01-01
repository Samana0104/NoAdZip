#include "NAacPackets.h"

#include "NAacTables.h"
#include "NSoundInput.h"
#include "NSoundSpeakers.h"
#include "NWavePacker.h"

namespace NoAdZip
{

NAacPackets::NAacPackets(const NPackJob& job, const NSoundInput& sound, quint8 maxLayout)
    : sound(&sound)
{
    sound.NeedSamples();
    const NSoundFormat& format = sound.GetFormat();
    // The closest rate that is not lower, if there is one
    const auto found = std::ranges::find_if(NAacTables::RATES.rbegin(), NAacTables::RATES.rend(), [&format](quint32 known)
                                            {
                                                return known >= format.rate;
                                            });
    constexpr quint32 DISC_RATE = 44100;
    const bool isOfDisc = format.rate % DISC_RATE == 0;
    this->rate = found != NAacTables::RATES.rend() ? *found : isOfDisc ? DISC_RATE * 2
                                                                       : NAacTables::RATES.front();
    const quint32 speakers = NSoundSpeakers::Get(format);
    std::optional<NAacPacker::NLayout> known;
    if(static_cast<unsigned>(std::popcount(speakers)) == format.channels)
    {
        known = NAacPacker::FindLayout(speakers, maxLayout);
    }
    this->channels = known || format.channels <= 2 ? format.channels : 2;
    constexpr quint32 STEREO = NSoundSpeakers::FRONT_LEFT | NSoundSpeakers::FRONT_RIGHT;
    this->layout = known ? std::move(*known) : NAacPacker::FindLayout(this->channels == 1 ? NSoundSpeakers::FRONT_CENTER : STEREO, maxLayout).value_or(NAacPacker::NLayout());
    this->layout.setup.rateIndex = static_cast<quint8>(std::ranges::find(NAacTables::RATES, this->rate) - NAacTables::RATES.begin());
    this->bitrate = NWavePacker::GetBitrate(job);
    if(this->bitrate == 0)
    {
        this->bitrate = NWavePacker::GetUsualBitrate(job.level, this->layout.sources.size(), this->rate);
    }
    this->count = NWaveReader::GetCount(sound.GetCount(), format.rate, this->rate);
}

std::vector<quint32> NAacPackets::Write(NFileWriter& out, const NMakeHead& makeHead) const
{
    constexpr size_t FRAMES_IN_RUN = 64;
    NWavePacker::NPlan plan;
    plan.frameSize = NAacPacker::FRAME_SIZE;
    plan.frameCount = (this->count + NAacPacker::DELAY + plan.frameSize - 1) / plan.frameSize;
    plan.framesInRun = FRAMES_IN_RUN;
    plan.before = NAacPacker::BEFORE;
    plan.after = NAacPacker::AFTER;
    NWaveReader reader(this->sound->Open(), this->sound->GetFormat(), this->channels, this->rate);
    const NAacPacker packer(this->layout, this->rate, this->channels, this->bitrate);
    std::vector<quint32> sizes;
    NWavePacker::Run(
        reader, plan, [&packer](std::span<const float> samples, [[maybe_unused]] quint64 firstFrame, size_t frameCount)
        {
            NWavePacker::NPackets packets = packer.Pack(samples, frameCount);
            return packets;
        },
        [&out, &makeHead, &sizes](NWavePacker::NPackets&& packets)
        {
            for(const std::vector<quint8>& packet : packets)
            {
                if(makeHead)
                {
                    out.Write(makeHead(packet.size()));
                }
                out.Write(packet);
                sizes.push_back(static_cast<quint32>(packet.size()));
            }
        });
    return sizes;
}

const NAacPacker::NLayout& NAacPackets::GetLayout() const
{
    return this->layout;
}

quint32 NAacPackets::GetRate() const
{
    return this->rate;
}

quint32 NAacPackets::GetBitrate() const
{
    return this->bitrate;
}

quint64 NAacPackets::GetCount() const
{
    return this->count;
}

QByteArray NAacPackets::MakeSetup() const
{
    const NAacPacker packer(this->layout, this->rate, this->channels, this->bitrate);
    const QByteArray setup = packer.MakeSetup();
    return setup;
}

NPackSlot NAacPackets::GetRateSlot()
{
    const NPackSlot slot = NWavePacker::GetRateSlot({ 64, 96, 128, 160, 192, 256, 320 });
    return slot;
}

}
