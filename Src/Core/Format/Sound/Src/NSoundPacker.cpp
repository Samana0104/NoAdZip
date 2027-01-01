#include "NSoundPacker.h"

#include "NArchiveError.h"
#include "NOrderedPool.h"
#include "NSoundInput.h"

namespace NoAdZip
{

std::vector<quint32> NSoundPacker::Run(const NSoundInput& sound, size_t blockSize, const NPack& pack, const NWatch& watch, NByteSink& sink)
{
    std::vector<quint32> sizes = Run(sound.Open(), sound.GetFormat(), blockSize, pack, watch, sink);
    return sizes;
}

std::vector<quint32> NSoundPacker::Run(NSourcePtr source, const NSoundFormat& format, size_t blockSize, const NPack& pack, const NWatch& watch, NByteSink& sink)
{
    constexpr size_t MIN_JOB_SIZE = 65536; // Smaller jobs would spend their time waiting.
    const size_t channels = format.channels;
    const size_t blocksInJob = std::max<size_t>(1, MIN_JOB_SIZE / blockSize);
    std::vector<quint32> sizes;
    NSampleReader reader(std::move(source), format);
    NOrderedPool pool(std::max(1U, std::thread::hardware_concurrency()));
    quint64 number = 0;
    bool isAtEnd = false;
    while(!isAtEnd)
    {
        const auto samples = std::make_shared<NSamples>(reader.Read(blockSize * blocksInJob));
        isAtEnd = samples->size() < blockSize * blocksInJob * channels;
        if(samples->empty())
        {
            break;
        }
        if(watch)
        {
            watch(*samples);
        }
        pool.Add([&pack, &sink, &sizes, samples, number, length = blockSize * channels]
                 {
                     std::vector<std::vector<quint8>> blocks;
                     for(size_t start = 0; start < samples->size(); start += length)
                     {
                         const std::span<const qint32> rest = std::span<const qint32>(*samples).subspan(start);
                         blocks.push_back(pack(rest.first(std::min(length, rest.size())), number + blocks.size()));
                     }
                     return [&sink, &sizes, blocks = std::move(blocks)]
                     {
                         for(const std::vector<quint8>& block : blocks)
                         {
                             sink.Write(block);
                             sizes.push_back(static_cast<quint32>(block.size()));
                         }
                     };
                 });
        number += blocksInJob;
    }
    pool.Finish();
    return sizes;
}

void NSoundPacker::CheckFormat(const NSoundInput& sound, unsigned maxChannels, unsigned maxBits, const QString& suffix)
{
    sound.NeedSamples();
    const NSoundFormat& format = sound.GetFormat();
    if(format.isFloat || format.isDsd || format.channels > maxChannels || format.bits > maxBits)
    {
        ThrowUnsupported(QStringLiteral("%1: %2 x %3%4").arg(suffix).arg(format.channels).arg(format.bits).arg(format.isFloat ? QStringLiteral(" float") : QString()));
    }
}

}
