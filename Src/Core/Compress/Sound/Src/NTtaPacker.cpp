#include "NTtaPacker.h"

#include "NLsbBitWriter.h"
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

void WriteNumber(NLsbBitWriter& bits, NChannel& channel, qint32 number)
{
    constexpr unsigned STEP = 32;
    const quint32 positive = static_cast<quint32>(number);
    const quint32 value = number > 0 || positive == 0U - positive ? positive * 2 - (number == 0 ? 0 : 1) : 0U - positive * 2;
    const unsigned smallBits = channel.small.GetBits();
    const quint32 limit = 1U << smallBits;
    if(value < limit)
    {
        bits.Write(0, 1);
        bits.Write(value, smallBits);
    }
    else
    {
        const quint32 rest = value - limit;
        const unsigned largeBits = channel.large.GetBits();
        quint32 ones = (rest >> largeBits) + 1;
        for(; ones >= STEP; ones -= STEP)
        {
            bits.Write(~0U, STEP);
        }
        bits.Write((1U << ones) - 1, ones + 1); // ends with a zero
        bits.Write(rest & ((1U << largeBits) - 1), largeBits);
        channel.large.Update(rest);
    }
    channel.small.Update(value);
}

}

std::vector<quint8> NTtaPacker::Pack(std::span<const qint32> samples, const NSoundFormat& format)
{
    const unsigned sampleSize = format.GetSampleSize();
    NLsbBitWriter bits;
    std::vector<NChannel> channels(format.channels, NChannel{ NTtaFilter(sampleSize, NTtaBlock::NKey{}), {}, {}, 0 });
    std::vector<qint32> values(format.channels);
    for(size_t start = 0; start < samples.size(); start += format.channels)
    {
        // Each channel holds the difference to the next one. The numbers may overflow.
        std::ranges::copy(samples.subspan(start, format.channels), values.begin());
        for(size_t number = 0; number + 1 < values.size(); number++)
        {
            values[number] = static_cast<qint32>(static_cast<quint32>(values[number + 1]) - static_cast<quint32>(values[number]));
        }
        if(values.size() > 1)
        {
            values.back() = static_cast<qint32>(static_cast<quint32>(values.back()) - static_cast<quint32>(values[values.size() - 2] / 2));
        }
        for(size_t number = 0; number < channels.size(); number++)
        {
            NChannel& channel = channels[number];
            const quint32 filtered = static_cast<quint32>(values[number]) - static_cast<quint32>(NTtaFilter::GetKept(channel.last, sampleSize));
            channel.last = values[number];
            const qint32 error = static_cast<qint32>(filtered - static_cast<quint32>(channel.filter.Predict()));
            channel.filter.Update(error, static_cast<qint32>(filtered));
            WriteNumber(bits, channel, error);
        }
    }
    bits.Align();
    std::vector<quint8> packed = std::move(bits.GetBytes());
    return packed;
}

}
