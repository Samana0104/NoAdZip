#include "NWavePacker.h"

#include "NOrderedPool.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView BIT_RATE{ "bitRate" };

}

void NWavePacker::Run(NWaveReader& reader, const NPlan& plan, const NPack& pack, const NWrite& write)
{
    const size_t channels = reader.GetChannels();
    NOrderedPool pool(std::max(1U, std::thread::hardware_concurrency()));
    std::vector<float> waiting((plan.before + plan.lead) * channels); // starts with the samples in front of the next run
    for(quint64 first = 0; first < plan.frameCount; first += plan.framesInRun)
    {
        const size_t count = static_cast<size_t>(std::min<quint64>(plan.framesInRun, plan.frameCount - first));
        const size_t needed = (plan.before + count * plan.frameSize + plan.after) * channels;
        if(waiting.size() < needed)
        {
            const std::vector<float> more = reader.Read((needed - waiting.size()) / channels);
            waiting.insert(waiting.end(), more.begin(), more.end());
            waiting.resize(std::max(waiting.size(), needed));
        }
        const auto samples = std::make_shared<std::vector<float>>(waiting.begin(), waiting.begin() + static_cast<ptrdiff_t>(needed));
        waiting.erase(waiting.begin(), waiting.begin() + static_cast<ptrdiff_t>(count * plan.frameSize * channels));
        pool.Add([&pack, &write, samples, first, count]
                 {
                     const auto packets = std::make_shared<NPackets>(pack(*samples, first, count));
                     return [&write, packets]
                     {
                         write(std::move(*packets));
                     };
                 });
    }
    pool.Finish();
}

NPackSlot NWavePacker::GetRateSlot(const std::vector<quint32>& rates)
{
    NPackSlot slot{ BIT_RATE, NSlotKind::CHOICE, {}, false, { QString() }, {} };
    for(const quint32 rate : rates)
    {
        slot.choices.push_back(QString::number(rate));
    }
    return slot;
}

quint32 NWavePacker::GetBitrate(const NPackJob& job)
{
    const quint32 rate = job.values.value(BIT_RATE).toUInt();
    return rate;
}

quint32 NWavePacker::GetUsualBitrate(NPackLevel level, size_t channels, quint32 rate)
{
    // For two channels of a disc
    constexpr quint32 FAST = 128;
    constexpr quint32 NORMAL = 192;
    constexpr quint32 BEST = 320;
    constexpr quint32 FULL_RATE = 44100;
    const quint32 usual = level == NPackLevel::FAST ? FAST : level == NPackLevel::BEST ? BEST
                                                                                       : NORMAL;
    return static_cast<quint32>(usual * channels / 2 * std::min(rate, FULL_RATE) / FULL_RATE);
}

}
