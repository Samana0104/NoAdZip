#include "NTtaBlock.h"

#include "NArchiveError.h"
#include "NLsbBitReader.h"
#include "NMemorySource.h"
#include "NTtaModel.h"

namespace NoAdZip
{

namespace
{

struct NChannel
{
    NTtaFilter filter;
    NTtaSize small;
    NTtaSize large;
    qint32 last = 0;
};

[[nodiscard]] qint32 ReadNumber(NLsbBitReader& bits, NChannel& channel)
{
    quint32 ones = 0;
    while(true)
    {
        constexpr unsigned STEP = 32;
        bits.Fill();
        const unsigned count = static_cast<unsigned>(std::countr_one(bits.Peek(STEP)));
        ones += count;
        if(count < STEP)
        {
            bits.Drop(count + 1);
            break;
        }
        bits.Drop(STEP);
        bits.CheckEnd();
    }
    const bool isLarge = ones > 0;
    const unsigned size = (isLarge ? channel.large : channel.small).GetBits();
    quint32 value = ((isLarge ? ones - 1 : 0) << size) + bits.Read(size);
    if(isLarge)
    {
        channel.large.Update(value);
        value += 1U << channel.small.GetBits();
    }
    channel.small.Update(value);
    return static_cast<qint32>((value & 1) != 0 ? (value >> 1) + 1 : 0U - (value >> 1));
}

}

NTtaBlock::NKey NTtaBlock::MakeKey(const QByteArray& password)
{
    constexpr quint64 POLYNOMIAL = 0x42F0E1EBA9EA3693;
    quint64 crc = ~0ULL;
    for(const char letter : password)
    {
        crc ^= static_cast<quint64>(static_cast<quint8>(letter)) << 56;
        for(int bit = 0; bit < 8; bit++)
        {
            crc = crc >> 63 != 0 ? crc << 1 ^ POLYNOMIAL : crc << 1;
        }
    }
    crc = ~crc;
    NKey key;
    for(size_t index = 0; index < key.size(); index++)
    {
        key[index] = static_cast<qint8>(crc >> (index * 8));
    }
    return key;
}

void NTtaBlock::Unpack(const QByteArray& packed, const NSoundFormat& format, const NKey& key, size_t count, NSampleSource::NSamples& out)
{
    const unsigned sampleSize = format.GetSampleSize();
    const NInputPtr input = MakeInput(std::make_unique<NMemorySource>(packed));
    NLsbBitReader bits(*input);
    std::vector<NChannel> channels(format.channels, NChannel{ NTtaFilter(sampleSize, key), {}, {}, 0 });
    const size_t start = out.size();
    out.resize(start + count * format.channels);
    for(size_t index = 0; index < count; index++)
    {
        const std::span<qint32> samples = std::span(out).subspan(start + index * format.channels, format.channels);
        for(size_t number = 0; number < channels.size(); number++)
        {
            NChannel& channel = channels[number];
            const qint32 error = ReadNumber(bits, channel);
            const quint32 filtered = static_cast<quint32>(error) + static_cast<quint32>(channel.filter.Predict());
            channel.filter.Update(error, static_cast<qint32>(filtered));
            channel.last = static_cast<qint32>(filtered + static_cast<quint32>(NTtaFilter::GetKept(channel.last, sampleSize)));
            samples[number] = channel.last;
        }
        // Each channel holds the difference to the next one.
        if(samples.size() > 1)
        {
            samples.back() = static_cast<qint32>(static_cast<quint32>(samples.back()) + static_cast<quint32>(samples[samples.size() - 2] / 2));
            for(size_t number = samples.size() - 1; number > 0; number--)
            {
                samples[number - 1] = static_cast<qint32>(static_cast<quint32>(samples[number]) - static_cast<quint32>(samples[number - 1]));
            }
        }
        constexpr size_t CHECK_STEP = 1024;
        if(index % CHECK_STEP == 0)
        {
            bits.CheckEnd();
        }
    }
    bits.CheckEnd();
}

}
